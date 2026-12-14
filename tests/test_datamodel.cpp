#include <QtTest>
#include <QTemporaryDir>
#include <QFile>
#include <QDataStream>
#include <QByteArray>

#include "../../libs/files/esm/esmreader.hpp"
#include "../../libs/files/esm/esmwriter.hpp"
#include "../../libs/files/esm/tes4.hpp"
#include "../../libs/files/esm/common.hpp"
#include "../../libs/files/esm/npcrecord.hpp"
#include "../../libs/files/esm/weaprecord.hpp"
#include "../../libs/files/esm/armorrecord.hpp"
#include "../../libs/files/esm/spellrecord.hpp"
#include "../../libs/files/esm/questrecord.hpp"
#include "../../model/world/idcollection.hpp"
#include "../../model/world/record.hpp"
#include "../../model/world/ckid.hpp"
#include "../../src/model/world/data.hpp"

class TestDataModel : public QObject
{
    Q_OBJECT

private slots:
    void testNpcRecord_DefaultValues();
    void testStringToType();
    void testNpcRecord_SetProperties();
    void testWeaponRecord_DefaultValues();
    void testWeaponRecord_SetProperties();
    void testArmorRecord_DefaultValues();
    void testArmorRecord_SetProperties();
    void testSpellRecord_DefaultValues();
    void testQuestRecord_DefaultValues();
    void testCollection_AppendRecord();
    void testCollection_SearchById();
    void testCollection_RemoveRecord();
    void testRecord_State_Transitions();
    void testMasterManagement();
    void testRefrRecord_DefaultValues();
    void testDeferredMasterLookupsAndArmorParsing();
};

void TestDataModel::testNpcRecord_DefaultValues()
{
    NpcRecord npc;
    
    // Verify default values
    QVERIFY(npc.editorId.isEmpty());
    QVERIFY(npc.fullName.isEmpty());
    QCOMPARE(npc.formId, 0u);
    QCOMPARE(npc.level, 0);
    QCOMPARE(npc.race, 0);
    QCOMPARE(npc.faction, 0);
}

void TestDataModel::testNpcRecord_SetProperties()
{
    NpcRecord npc;
    
    npc.editorId = "TestNPC";
    npc.fullName = "Test Character";
    npc.formId = 0x00012345;
    npc.level = 25;
    npc.race = 7;
    npc.faction = 3;
    
    QCOMPARE(npc.editorId, QString("TestNPC"));
    QCOMPARE(npc.fullName, QString("Test Character"));
    QCOMPARE(npc.formId, 0x00012345u);
    QCOMPARE(npc.level, 25);
    QCOMPARE(npc.race, 7);
    QCOMPARE(npc.faction, 3);
}

void TestDataModel::testWeaponRecord_DefaultValues()
{
    WeaponRecord weapon;
    
    QVERIFY(weapon.editorId.isEmpty());
    QCOMPARE(weapon.formId, 0u);
    QCOMPARE(weapon.damage, 0.0f);
    QCOMPARE(weapon.speed, 0.0f);
    QCOMPARE(weapon.weight, 0.0f);
    QCOMPARE(weapon.value, 0);
}

void TestDataModel::testWeaponRecord_SetProperties()
{
    WeaponRecord weapon;
    
    weapon.editorId = "TestSword";
    weapon.formId = 0x0001ABCD;
    weapon.damage = 15.5f;
    weapon.speed = 1.2f;
    weapon.weight = 20.0f;
    weapon.value = 150;
    
    QCOMPARE(weapon.editorId, QString("TestSword"));
    QCOMPARE(weapon.formId, 0x0001ABCDu);
    QVERIFY(qFuzzyCompare(weapon.damage, 15.5f));
    QVERIFY(qFuzzyCompare(weapon.speed, 1.2f));
    QVERIFY(qFuzzyCompare(weapon.weight, 20.0f));
    QCOMPARE(weapon.value, 150);
}

void TestDataModel::testArmorRecord_DefaultValues()
{
    ArmorRecord armor;
    
    QVERIFY(armor.editorId.isEmpty());
    QCOMPARE(armor.formId, 0u);
    QCOMPARE(armor.armorRating, 0);
    QCOMPARE(armor.weight, 0.0f);
    QCOMPARE(armor.value, 0);
}

void TestDataModel::testArmorRecord_SetProperties()
{
    ArmorRecord armor;
    
    armor.editorId = "TestHelmet";
    armor.formId = 0x0002FFFF;
    armor.armorRating = 45;
    armor.weight = 12.5f;
    armor.value = 300;
    
    QCOMPARE(armor.editorId, QString("TestHelmet"));
    QCOMPARE(armor.formId, 0x0002FFFFu);
    QCOMPARE(armor.armorRating, 45);
    QVERIFY(qFuzzyCompare(armor.weight, 12.5f));
    QCOMPARE(armor.value, 300);
}

void TestDataModel::testSpellRecord_DefaultValues()
{
    SpellRecord spell;
    
    QVERIFY(spell.editorId.isEmpty());
    QCOMPARE(spell.formId, 0u);
    QCOMPARE(spell.cost, 0);
}

void TestDataModel::testQuestRecord_DefaultValues()
{
    QuestRecord quest;
    
    QVERIFY(quest.editorId.isEmpty());
    QCOMPARE(quest.formId, 0u);
    QVERIFY(quest.questName.isEmpty());
    QCOMPARE(quest.questType, 0);
}

void TestDataModel::testCollection_AppendRecord()
{
    IdCollection<NpcRecord> collection;
    
    NpcRecord npc1;
    npc1.editorId = "NPC_One";
    npc1.formId = 0x00012345;
    
    NpcRecord npc2;
    npc2.editorId = "NPC_Two";
    npc2.formId = 0x00012346;
    
    collection.add(npc1);
    QCOMPARE(collection.size(), 1);
    
    collection.add(npc2);
    QCOMPARE(collection.size(), 2);
    
    QCOMPARE(collection.getId(0), QString("NPC_One"));
    QCOMPARE(collection.getId(1), QString("NPC_Two"));
}

void TestDataModel::testCollection_SearchById()
{
    IdCollection<NpcRecord> collection;
    
    NpcRecord npc1;
    npc1.editorId = "dragon";
    npc1.formId = 0x00012345;
    
    NpcRecord npc2;
    npc2.editorId = "dragonknight";
    npc2.formId = 0x00012346;
    
    NpcRecord npc3;
    npc3.editorId = "merchant";
    npc3.formId = 0x00012347;
    
    collection.add(npc1);
    collection.add(npc2);
    collection.add(npc3);
    
    QCOMPARE(collection.searchId("dragon"), 0);
    QCOMPARE(collection.searchId("dragonknight"), 1);
    QCOMPARE(collection.searchId("merchant"), 2);
    QCOMPARE(collection.searchId("nonexistent"), -1);
}

void TestDataModel::testCollection_RemoveRecord()
{
    IdCollection<NpcRecord> collection;
    
    for (int i = 0; i < 5; i++)
    {
        NpcRecord npc;
        npc.editorId = QString("NPC_%1").arg(i);
        npc.formId = 0x00010000 + i;
        collection.add(npc);
    }
    
    QCOMPARE(collection.size(), 5);
    
    // Remove middle record
    collection.removeRows(2, 1);
    QCOMPARE(collection.size(), 4);
    
    // Verify remaining records
    QCOMPARE(collection.getId(0), QString("NPC_0"));
    QCOMPARE(collection.getId(1), QString("NPC_1"));
    QCOMPARE(collection.getId(2), QString("NPC_3"));
    QCOMPARE(collection.getId(3), QString("NPC_4"));
}

void TestDataModel::testRecord_State_Transitions()
{
    Record<NpcRecord> record;
    
    // Default state should be State_Base
    QCOMPARE(record.state, State_Base);
    
    // Test state transitions
    NpcRecord npc;
    npc.editorId = "TestNPC";
    
    record.setModified(npc);
    QCOMPARE(record.state, State_Modified);
    
    // Test merge
    record.merge();
    QCOMPARE(record.state, State_Base);
}

void TestDataModel::testStringToType()
{
    QCOMPARE(CkId::stringToType(QStringLiteral("Actors")), CkId::Type_Npc_);
    QCOMPARE(CkId::stringToType(QStringLiteral("NPC_")), CkId::Type_Npc_);
    QCOMPARE(CkId::stringToType(QStringLiteral("NPC")), CkId::Type_Npc_);
    QCOMPARE(CkId::stringToType(QStringLiteral("WEAP_")), CkId::Type_Weap_);
    QCOMPARE(CkId::stringToType(QStringLiteral("MGEF")), CkId::Type_Magic_);
    QCOMPARE(CkId::stringToType(QStringLiteral("CELL")), CkId::Type_Cel_);
    QCOMPARE(CkId::stringToType(QStringLiteral("REFR")), CkId::Type_Refr_);
    QCOMPARE(CkId::stringToType(QStringLiteral("LCTN")), CkId::Type_LOCT_);
    QCOMPARE(CkId::stringToType(QStringLiteral("WRLD")), CkId::Type_WRLD_);
    QCOMPARE(CkId::stringToType(QStringLiteral("NONSENSE")), CkId::Type_None);
    QCOMPARE(CkId::stringToType(QString()), CkId::Type_None);
}

void TestDataModel::testMasterManagement()
{
    FilePaths paths;
    Data data(QStringList{}, paths);
    QCOMPARE(data.getMasters().size(), 0);

    data.addMaster(QStringLiteral("Skyrim.esm"), 123456);
    QVERIFY(data.hasMaster(QStringLiteral("Skyrim.esm")));
    QVERIFY(data.hasMaster(QStringLiteral("skyrim.esm")));
    QCOMPARE(data.getMasters().size(), 1);
    QCOMPARE(data.getMasters()[0].name, QStringLiteral("Skyrim.esm"));
    QCOMPARE(data.getMasters()[0].size, static_cast<quint64>(123456));

    data.addMaster(QStringLiteral("Dawnguard.esm"), 654321);
    QCOMPARE(data.getMasters().size(), 2);

    data.addMaster(QStringLiteral("Skyrim.esm"), 999);
    QCOMPARE(data.getMasters().size(), 2);

    QVERIFY(data.removeMaster(QStringLiteral("Skyrim.esm")));
    QCOMPARE(data.getMasters().size(), 1);
    QVERIFY(!data.hasMaster(QStringLiteral("Skyrim.esm")));
    QVERIFY(data.hasMaster(QStringLiteral("Dawnguard.esm")));

    QVERIFY(!data.removeMaster(QStringLiteral("NonExistent.esm")));
}

void TestDataModel::testRefrRecord_DefaultValues()
{
    RefrRecord refr;
    QCOMPARE(refr.formId, 0u);
    QCOMPARE(refr.baseId, 0u);
    QCOMPARE(refr.posX, 0.0f);
    QCOMPARE(refr.posY, 0.0f);
    QCOMPARE(refr.posZ, 0.0f);
    QCOMPARE(refr.rotX, 0.0f);
    QCOMPARE(refr.rotY, 0.0f);
    QCOMPARE(refr.rotZ, 0.0f);
    QCOMPARE(refr.scale, 1.0f);
    QCOMPARE(refr.owner, 0u);
    QCOMPARE(refr.lockLevel, 0u);
    QCOMPARE(refr.initiallyDisabled, false);
}

void TestDataModel::testDeferredMasterLookupsAndArmorParsing()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString masterName = QStringLiteral("DeferredTestMaster.esm");
    const QString masterPath = dir.filePath(masterName);
    {
        QFile file(masterPath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        ESMWriter w;
        w.setFileFlags(0x01); // Master
        w.save(file);

        // STAT record (0x00001001)
        w.startGrup(NAME('STAT'), 0);
        RecHeader statHdr;
        statHdr.id = 0x00001001;
        w.startRecord(NAME('STAT'), statHdr);
        w.writeSubZString(NAME('EDID'), QStringLiteral("TestCrateStatic"));
        w.writeSubZString(NAME('MODL'), QStringLiteral("Architecture\\Crate01.nif"));
        w.endRecord();
        w.endGrup();

        // OMOD record (0x00002002)
        w.startGrup(NAME('OMOD'), 0);
        RecHeader omodHdr;
        omodHdr.id = 0x00002002;
        w.startRecord(NAME('OMOD'), omodHdr);
        w.writeSubZString(NAME('EDID'), QStringLiteral("mod_Lawgiver_Receiver_Standard"));
        w.writeSubZString(NAME('MODL'), QStringLiteral("Weapons\\Lawgiver\\lawgiver1.nif"));
        w.endRecord();
        w.endGrup();

        // ARMA record (0x00003003)
        w.startGrup(NAME('ARMA'), 0);
        RecHeader armaHdr;
        armaHdr.id = 0x00003003;
        w.startRecord(NAME('ARMA'), armaHdr);
        w.writeSubZString(NAME('EDID'), QStringLiteral("Spacesuit_Arma"));
        w.writeSubZString(NAME('MOD2'), QStringLiteral("Clothes\\Spacesuit\\Suit.nif"));
        w.endRecord();
        w.endGrup();

        // ARMO record (0x00004004) with 4-byte ARMA FormID in MODL + MOD2 world model
        w.startGrup(NAME('ARMO'), 0);
        RecHeader armoHdr;
        armoHdr.id = 0x00004004;
        w.startRecord(NAME('ARMO'), armoHdr);
        w.writeSubZString(NAME('EDID'), QStringLiteral("Spacesuit_Constellation"));
        w.writeSubData<quint32>(NAME('MODL'), 0x00003003);
        w.writeSubZString(NAME('MOD2'), QStringLiteral("Clothes\\Spacesuit\\SuitGround.nif"));
        w.endRecord();
        w.endGrup();

        w.close();
        file.close();
    }

    FilePaths paths;
    paths.dataDir = QDir(dir.path());
    Data data(QStringList{ masterPath }, paths);
    data.preload(masterName, true);

    // 1. Single-record deferred STAT lookup without pre-materializing STAT
    QCOMPARE(data.getStatCollection().size(), 0);
    QCOMPARE(data.getModelPathForFormId(0x00001001), QStringLiteral("Architecture\\Crate01.nif"));

    // 2. Single-record deferred OMOD lookup via OBTS without pre-materializing OMOD
    QCOMPARE(data.getOmodCollection().size(), 0);
    QByteArray obts(18 + 7, '\0');
    quint32 includeCount = 1;
    quint32 omodId = 0x00002002;
    std::memcpy(obts.data(), &includeCount, 4);
    obts[15] = 0; // keywordCount = 0 -> includes start at offset 18
    std::memcpy(obts.data() + 18, &omodId, 4);
    QVector<RawSubRecord> rawSubs;
    rawSubs.append({ NAME('OBTS'), obts });
    QCOMPARE(data.resolveOmodTemplateModel(rawSubs), QStringLiteral("Weapons\\Lawgiver\\lawgiver1.nif"));

    // 3. Deferred header-only EDID lookup
    QCOMPARE(data.editorIdForFormId(0x00001001), QStringLiteral("TestCrateStatic"));
    QCOMPARE(data.editorIdForFormId(0x00004004), QStringLiteral("Spacesuit_Constellation"));

    // 4. Deferred ARMO parsing: 4-byte MODL must NOT become binary garbage in modelPath
    QCOMPARE(data.getModelPathForFormId(0x00004004), QStringLiteral("Clothes\\Spacesuit\\SuitGround.nif"));
    QCOMPARE(data.getArmorCollection().size(), 1);
    const ArmorRecord& armo = data.getArmorCollection().getRecord(0).get();
    QCOMPARE(armo.editorId, QStringLiteral("Spacesuit_Constellation"));
    QCOMPARE(armo.modelPath, QStringLiteral("Clothes\\Spacesuit\\SuitGround.nif"));
    QCOMPARE(armo.armatureIds, QVector<quint32>{ 0x00003003 });
}

QTEST_MAIN(TestDataModel)
#include "test_datamodel.moc"
