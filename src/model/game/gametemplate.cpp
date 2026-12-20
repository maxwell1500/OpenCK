#include "gametemplate.hpp"

#include "../doc/document.hpp"
#include "../world/data.hpp"
#include "../../../libs/components/tesfullname.hpp"
#include "../../../libs/components/tier1_components.hpp"
#include "../../../libs/components/tier3_components.hpp"
#include "../../../libs/files/esm/alchrecord.hpp"
#include "../../../libs/files/esm/ammorecord.hpp"
#include "../../../libs/files/esm/armorrecord.hpp"
#include "../../../libs/files/esm/cellrecord.hpp"
#include "../../../libs/files/esm/conditionrecord.hpp"
#include "../../../libs/files/esm/contrecord.hpp"
#include "../../../libs/files/esm/dialrecord.hpp"
#include "../../../libs/files/esm/doorrecord.hpp"
#include "../../../libs/files/esm/glob.hpp"
#include "../../../libs/files/esm/inforecord.hpp"
#include "../../../libs/files/esm/npcrecord.hpp"
#include "../../../libs/files/esm/questrecord.hpp"
#include "../../../libs/files/esm/refrecord.hpp"
#include "../../../libs/files/esm/scriptrecord.hpp"
#include "../../../libs/files/esm/spellrecord.hpp"
#include "../../../libs/files/esm/statrecord.hpp"
#include "../../../libs/files/esm/Tes3record.hpp"
#include "../../../libs/files/esm/weaprecord.hpp"
#include "../../../libs/files/nif/nifparser.hpp"

#include <QDir>
#include <QFileInfo>
#include <QVector>

#include <cmath>
#include <cstring>

namespace
{

constexpr float kPi = 3.14159265358979323846f;

QString slugifyTitle(const QString& title)
{
    QString out;
    bool prevUnderscore = false;
    for (QChar ch : title.toLower())
    {
        if (ch.isLetterOrNumber())
        {
            out.append(ch);
            prevUnderscore = false;
        }
        else if (!prevUnderscore && !out.isEmpty())
        {
            out.append(QLatin1Char('_'));
            prevUnderscore = true;
        }
    }
    while (out.endsWith(QLatin1Char('_')))
        out.chop(1);
    if (out.isEmpty())
        out = QStringLiteral("starter_game");
    return out;
}

Nif::TriShape makeBoxShape(const QString& name,
                           float minX, float minY, float minZ,
                           float maxX, float maxY, float maxZ,
                           const Nif::Color4& color)
{
    Nif::TriShape shape;
    shape.name = name;
    shape.baseColor = color;

    struct FaceDef
    {
        Nif::Vector3 corners[4];
        Nif::Vector3 normal;
    };

    const FaceDef faces[6] = {
        // Top (+Z)
        { { {minX, minY, maxZ}, {maxX, minY, maxZ}, {maxX, maxY, maxZ}, {minX, maxY, maxZ} }, {0, 0, 1} },
        // Bottom (-Z)
        { { {minX, maxY, minZ}, {maxX, maxY, minZ}, {maxX, minY, minZ}, {minX, minY, minZ} }, {0, 0, -1} },
        // Front (+Y)
        { { {maxX, maxY, minZ}, {minX, maxY, minZ}, {minX, maxY, maxZ}, {maxX, maxY, maxZ} }, {0, 1, 0} },
        // Back (-Y)
        { { {minX, minY, minZ}, {maxX, minY, minZ}, {maxX, minY, maxZ}, {minX, minY, maxZ} }, {0, -1, 0} },
        // Right (+X)
        { { {maxX, minY, minZ}, {maxX, maxY, minZ}, {maxX, maxY, maxZ}, {maxX, minY, maxZ} }, {1, 0, 0} },
        // Left (-X)
        { { {minX, maxY, minZ}, {minX, minY, minZ}, {minX, minY, maxZ}, {minX, maxY, maxZ} }, {-1, 0, 0} },
    };

    const Nif::Vector2 uvs[4] = { {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f} };

    for (const FaceDef& f : faces)
    {
        const unsigned int base = static_cast<unsigned int>(shape.vertices.size());
        for (int i = 0; i < 4; ++i)
        {
            shape.vertices.append(f.corners[i]);
            shape.uvs.append(uvs[i]);
            shape.normals.append(f.normal);
            shape.colors.append(color);
        }
        shape.indices.append(base + 0);
        shape.indices.append(base + 1);
        shape.indices.append(base + 2);
        shape.indices.append(base + 0);
        shape.indices.append(base + 2);
        shape.indices.append(base + 3);
    }

    return shape;
}

Nif::TriShape makeCylinderShape(const QString& name,
                                float cx, float cy, float z0, float z1,
                                float radius, int sides,
                                const Nif::Color4& color)
{
    Nif::TriShape shape;
    shape.name = name;
    shape.baseColor = color;

    // Side ring vertices
    for (int i = 0; i < sides; ++i)
    {
        const float a0 = (2.0f * kPi * i) / sides;
        const float a1 = (2.0f * kPi * ((i + 1) % sides)) / sides;
        const float x0 = cx + radius * std::cos(a0);
        const float y0 = cy + radius * std::sin(a0);
        const float x1 = cx + radius * std::cos(a1);
        const float y1 = cy + radius * std::sin(a1);
        const float nx = std::cos((a0 + a1) * 0.5f);
        const float ny = std::sin((a0 + a1) * 0.5f);

        const unsigned int base = static_cast<unsigned int>(shape.vertices.size());
        shape.vertices.append({ x0, y0, z0 });
        shape.vertices.append({ x1, y1, z0 });
        shape.vertices.append({ x1, y1, z1 });
        shape.vertices.append({ x0, y0, z1 });
        for (int k = 0; k < 4; ++k)
        {
            shape.normals.append({ nx, ny, 0.0f });
            shape.colors.append(color);
        }
        shape.uvs.append({ 0.0f, 0.0f });
        shape.uvs.append({ 1.0f, 0.0f });
        shape.uvs.append({ 1.0f, 1.0f });
        shape.uvs.append({ 0.0f, 1.0f });

        shape.indices.append(base + 0);
        shape.indices.append(base + 1);
        shape.indices.append(base + 2);
        shape.indices.append(base + 0);
        shape.indices.append(base + 2);
        shape.indices.append(base + 3);
    }

    // Top and bottom caps
    const unsigned int topCenter = static_cast<unsigned int>(shape.vertices.size());
    shape.vertices.append({ cx, cy, z1 });
    shape.normals.append({ 0.0f, 0.0f, 1.0f });
    shape.uvs.append({ 0.5f, 0.5f });
    shape.colors.append(color);

    const unsigned int botCenter = static_cast<unsigned int>(shape.vertices.size());
    shape.vertices.append({ cx, cy, z0 });
    shape.normals.append({ 0.0f, 0.0f, -1.0f });
    shape.uvs.append({ 0.5f, 0.5f });
    shape.colors.append(color);

    for (int i = 0; i < sides; ++i)
    {
        const float a0 = (2.0f * kPi * i) / sides;
        const float a1 = (2.0f * kPi * ((i + 1) % sides)) / sides;
        const float x0 = cx + radius * std::cos(a0);
        const float y0 = cy + radius * std::sin(a0);
        const float x1 = cx + radius * std::cos(a1);
        const float y1 = cy + radius * std::sin(a1);

        const unsigned int t0 = static_cast<unsigned int>(shape.vertices.size());
        shape.vertices.append({ x0, y0, z1 });
        shape.normals.append({ 0.0f, 0.0f, 1.0f });
        shape.uvs.append({ 0.5f + 0.5f * std::cos(a0), 0.5f + 0.5f * std::sin(a0) });
        shape.colors.append(color);

        shape.vertices.append({ x1, y1, z1 });
        shape.normals.append({ 0.0f, 0.0f, 1.0f });
        shape.uvs.append({ 0.5f + 0.5f * std::cos(a1), 0.5f + 0.5f * std::sin(a1) });
        shape.colors.append(color);

        shape.indices.append(topCenter);
        shape.indices.append(t0);
        shape.indices.append(t0 + 1);

        const unsigned int b0 = static_cast<unsigned int>(shape.vertices.size());
        shape.vertices.append({ x1, y1, z0 });
        shape.normals.append({ 0.0f, 0.0f, -1.0f });
        shape.uvs.append({ 0.5f + 0.5f * std::cos(a1), 0.5f + 0.5f * std::sin(a1) });
        shape.colors.append(color);

        shape.vertices.append({ x0, y0, z0 });
        shape.normals.append({ 0.0f, 0.0f, -1.0f });
        shape.uvs.append({ 0.5f + 0.5f * std::cos(a0), 0.5f + 0.5f * std::sin(a0) });
        shape.colors.append(color);

        shape.indices.append(botCenter);
        shape.indices.append(b0);
        shape.indices.append(b0 + 1);
    }

    return shape;
}

bool saveStarterNif(const QString& absPath, const QString& rootName, const QVector<Nif::TriShape>& shapes, QString* errorOut)
{
    Nif::NifParser parser;
    auto* root = new Nif::Node();
    root->name = rootName;
    for (Nif::TriShape s : shapes)
    {
        if (s.normals.size() != s.vertices.size())
            s.recalculateNormals();
        root->shapes.append(s);
    }
    parser.setRoot(root);
    if (!parser.save(absPath))
    {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to save starter NIF '%1'.").arg(absPath);
        return false;
    }
    return true;
}

QByteArray makeZBytes(const QString& text)
{
    QByteArray b = text.toUtf8();
    b.append('\0');
    return b;
}

QByteArray makeXtelPayload(quint32 destDoorRefFormId, float x, float y, float z, float rx, float ry, float rz)
{
    QByteArray bytes(32, '\0');
    char* p = bytes.data();
    std::memcpy(p + 0, &destDoorRefFormId, 4);
    std::memcpy(p + 4, &x, 4);
    std::memcpy(p + 8, &y, 4);
    std::memcpy(p + 12, &z, 4);
    std::memcpy(p + 16, &rx, 4);
    std::memcpy(p + 20, &ry, 4);
    std::memcpy(p + 24, &rz, 4);
    return bytes;
}

CtdaCondition makeGetStageCondition(quint32 questFormId, CtdaCondition::Comparison cmp, float stageValue)
{
    CtdaCondition cond;
    cond.comparison = cmp;
    cond.flags = 0;
    cond.functionId = 58; // GetStage
    cond.param1 = questFormId;
    cond.param2 = 0;
    cond.runOn = CtdaCondition::RunOn::Subject;
    cond.reference = 0;
    std::memcpy(&cond.unk1, &stageValue, sizeof(float));
    return cond;
}

void setFullAndModel(openck::FormComponents& components, const QString& fullName, const QString& modelPath)
{
    if (!fullName.isEmpty())
    {
        auto* fn = static_cast<tescomponents::TESFullName_Component*>(
            components.findByName(QStringLiteral("TESFullName")));
        if (!fn)
        {
            components.add<tescomponents::TESFullName_Component>();
            fn = static_cast<tescomponents::TESFullName_Component*>(
                components.findByName(QStringLiteral("TESFullName")));
        }
        if (fn)
            fn->fullName = fullName;
    }
    if (!modelPath.isEmpty())
    {
        auto* mdl = static_cast<tescomponents::TESModel_Component*>(
            components.findByName(QStringLiteral("TESModel")));
        if (!mdl)
        {
            components.add<tescomponents::TESModel_Component>();
            mdl = static_cast<tescomponents::TESModel_Component*>(
                components.findByName(QStringLiteral("TESModel")));
        }
        if (mdl)
            mdl->modelPath = modelPath;
    }
}

void setNpcAggression(NpcRecord& npc, quint8 aggression)
{
    if (auto* ai = static_cast<tescomponents::TESAIForm_Component*>(
            npc.components.findByName(QStringLiteral("TESAIForm"))))
    {
        ai->aggression = aggression;
        ai->confidence = 3;
        ai->morality = (aggression >= 2) ? 0 : 2;
        ai->disposition = (aggression >= 2) ? 0 : 60;
    }
}

// Helper to add a placed REFR to both Data and its parent CELL cleanly.
void addPlacedRef(Data& data,
                  quint32& nextId,
                  quint32 cellFormId,
                  const QString& editorId,
                  quint32 baseFormId,
                  float x, float y, float z,
                  float rx = 0.0f, float ry = 0.0f, float rz = 0.0f,
                  float scale = 1.0f,
                  const QByteArray& xtelPayload = QByteArray(),
                  quint32 explicitFormId = 0)
{
    RefrRecord refr;
    refr.blank();
    refr.formId = (explicitFormId != 0) ? explicitFormId : nextId++;
    refr.editorId = editorId;
    refr.baseId = baseFormId;
    refr.posX = x;
    refr.posY = y;
    refr.posZ = z;
    refr.rotX = rx;
    refr.rotY = ry;
    refr.rotZ = rz;
    refr.scale = scale;

    if (auto* comp = static_cast<tescomponents::BGSRefData_Component*>(
            refr.components.findByName(QStringLiteral("BGSRefData"))))
    {
        comp->hasName = true;
        comp->hasData = true;
        comp->dataFloats = 6;
    }

    if (!refr.editorId.isEmpty())
        refr.loadOrder.append(NAME('EDID'));
    refr.loadOrder.append(NAME('NAME'));
    refr.loadOrder.append(NAME('DATA'));
    if (scale != 1.0f)
        refr.loadOrder.append(NAME('XSCL'));
    if (!xtelPayload.isEmpty())
    {
        refr.rawSubRecords.append(RawSubRecord{ NAME('XTEL'), xtelPayload });
        refr.loadOrder.append(NAME('XTEL'));
    }

    data.addRef(refr);
    data.setRefrParentCell(refr.formId, cellFormId);
}

// TES3 helpers
QByteArray makeTes3FixedString(const QString& s, int width)
{
    QByteArray out(width, '\0');
    const QByteArray utf = s.toUtf8();
    std::memcpy(out.data(), utf.constData(), static_cast<size_t>(qMin(utf.size(), width)));
    return out;
}

void addTes3Sub(Tes3Record& rec, NAME tag, const QByteArray& payload)
{
    rec.rawSubRecords.append(RawSubRecord{ tag, payload });
    rec.loadOrder.append(tag);
}

void initTes3NamedRecord(Tes3Record& rec, NAME code, quint32 formId, const QString& editorId)
{
    rec.blank();
    rec.code = code;
    rec.formId = formId;
    rec.editorId = editorId;
    if (!editorId.isEmpty())
    {
        rec.nameIndex = 0;
        rec.nameRaw = makeZBytes(editorId);
        rec.loadOrder.append(NAME('NAME'));
    }
}

void appendTes3CellPlacedRef(Tes3Record& cell,
                              quint32 refNum,
                              const QString& baseId,
                              float x, float y, float z,
                              float rx = 0.0f, float ry = 0.0f, float rz = 0.0f,
                              const QString& destCell = QString(),
                              float destX = 0.0f, float destY = 0.0f, float destZ = 0.0f,
                              float destRz = 0.0f)
{
    QByteArray frmr(4, '\0');
    std::memcpy(frmr.data(), &refNum, 4);
    addTes3Sub(cell, NAME('FRMR'), frmr);
    addTes3Sub(cell, NAME('NAME'), makeZBytes(baseId));

    QByteArray posData(24, '\0');
    float vals[6] = { x, y, z, rx, ry, rz };
    std::memcpy(posData.data(), vals, 24);
    addTes3Sub(cell, NAME('DATA'), posData);

    if (!destCell.isEmpty())
    {
        QByteArray dodt(24, '\0');
        float dvals[6] = { destX, destY, destZ, 0.0f, 0.0f, destRz };
        std::memcpy(dodt.data(), dvals, 24);
        addTes3Sub(cell, NAME('DODT'), dodt);
        addTes3Sub(cell, NAME('DNAM'), makeZBytes(destCell));
    }
}

struct Tes3SpecItem
{
    QString editorId;
    QString fullName;
    QString modelPath;
    float weight = 1.0f;
    quint32 value = 10;
    quint16 damageOrRating = 10;
    quint32 cost = 15;
    quint8 aggression = 0;
};

void addTes3Stat(Data& data, const QString& editorId, const QString& modelPath)
{
    Tes3Record rec;
    initTes3NamedRecord(rec, NAME('STAT'), data.nextTes3FormId(), editorId);
    addTes3Sub(rec, NAME('MODL'), makeZBytes(modelPath));
    rec.parseComponents();
    data.tes3CollectionFor(NAME('STAT'))->add(rec);
}

void addTes3Door(Data& data, const QString& editorId, const QString& fullName, const QString& modelPath)
{
    Tes3Record rec;
    initTes3NamedRecord(rec, NAME('DOOR'), data.nextTes3FormId(), editorId);
    addTes3Sub(rec, NAME('MODL'), makeZBytes(modelPath));
    addTes3Sub(rec, NAME('FNAM'), makeZBytes(fullName));
    rec.parseComponents();
    data.tes3CollectionFor(NAME('DOOR'))->add(rec);
}

void addTes3Weap(Data& data, const Tes3SpecItem& item)
{
    Tes3Record rec;
    initTes3NamedRecord(rec, NAME('WEAP'), data.nextTes3FormId(), item.editorId);
    addTes3Sub(rec, NAME('MODL'), makeZBytes(item.modelPath));
    addTes3Sub(rec, NAME('FNAM'), makeZBytes(item.fullName));
    QByteArray wpdt(32, '\0');
    std::memcpy(wpdt.data() + 0, &item.weight, 4);
    std::memcpy(wpdt.data() + 4, &item.value, 4);
    quint16 type = 1;
    quint16 health = 200;
    float speed = 1.1f;
    float reach = 1.0f;
    std::memcpy(wpdt.data() + 8, &type, 2);
    std::memcpy(wpdt.data() + 10, &health, 2);
    std::memcpy(wpdt.data() + 12, &speed, 4);
    std::memcpy(wpdt.data() + 16, &reach, 4);
    quint8 dmg = static_cast<quint8>(qMin<quint16>(item.damageOrRating, 250));
    wpdt[22] = static_cast<char>(dmg);
    wpdt[23] = static_cast<char>(dmg + 4);
    addTes3Sub(rec, NAME('WPDT'), wpdt);
    rec.parseComponents();
    data.tes3CollectionFor(NAME('WEAP'))->add(rec);
}

void addTes3Armo(Data& data, const Tes3SpecItem& item)
{
    Tes3Record rec;
    initTes3NamedRecord(rec, NAME('ARMO'), data.nextTes3FormId(), item.editorId);
    addTes3Sub(rec, NAME('MODL'), makeZBytes(item.modelPath));
    addTes3Sub(rec, NAME('FNAM'), makeZBytes(item.fullName));
    QByteArray aodt(24, '\0');
    quint32 type = 1; // Cuirass
    std::memcpy(aodt.data() + 0, &type, 4);
    std::memcpy(aodt.data() + 4, &item.weight, 4);
    std::memcpy(aodt.data() + 8, &item.value, 4);
    quint32 health = 250;
    quint32 rating = item.damageOrRating;
    std::memcpy(aodt.data() + 16, &health, 4);
    std::memcpy(aodt.data() + 20, &rating, 4);
    addTes3Sub(rec, NAME('AODT'), aodt);
    rec.parseComponents();
    data.tes3CollectionFor(NAME('ARMO'))->add(rec);
}

void addTes3Alch(Data& data, const Tes3SpecItem& item)
{
    Tes3Record rec;
    initTes3NamedRecord(rec, NAME('ALCH'), data.nextTes3FormId(), item.editorId);
    addTes3Sub(rec, NAME('MODL'), makeZBytes(item.modelPath));
    addTes3Sub(rec, NAME('FNAM'), makeZBytes(item.fullName));
    QByteArray aldt(12, '\0');
    std::memcpy(aldt.data() + 0, &item.weight, 4);
    std::memcpy(aldt.data() + 4, &item.value, 4);
    addTes3Sub(rec, NAME('ALDT'), aldt);
    rec.parseComponents();
    data.tes3CollectionFor(NAME('ALCH'))->add(rec);
}

void addTes3Spel(Data& data, const Tes3SpecItem& item)
{
    Tes3Record rec;
    initTes3NamedRecord(rec, NAME('SPEL'), data.nextTes3FormId(), item.editorId);
    addTes3Sub(rec, NAME('FNAM'), makeZBytes(item.fullName));
    QByteArray spdt(12, '\0');
    quint32 type = 0;
    quint32 cost = item.cost;
    std::memcpy(spdt.data() + 0, &type, 4);
    std::memcpy(spdt.data() + 4, &cost, 4);
    addTes3Sub(rec, NAME('SPDT'), spdt);
    rec.parseComponents();
    data.tes3CollectionFor(NAME('SPEL'))->add(rec);
}

void addTes3Cont(Data& data,
                 const QString& editorId,
                 const QString& fullName,
                 const QString& modelPath,
                 const QVector<QPair<QString, qint32>>& items)
{
    Tes3Record rec;
    initTes3NamedRecord(rec, NAME('CONT'), data.nextTes3FormId(), editorId);
    addTes3Sub(rec, NAME('MODL'), makeZBytes(modelPath));
    addTes3Sub(rec, NAME('FNAM'), makeZBytes(fullName));
    QByteArray cndt(4, '\0');
    float cap = 200.0f;
    std::memcpy(cndt.data(), &cap, 4);
    addTes3Sub(rec, NAME('CNDT'), cndt);
    QByteArray flag(4, '\0');
    quint32 fl = 8;
    std::memcpy(flag.data(), &fl, 4);
    addTes3Sub(rec, NAME('FLAG'), flag);
    for (const auto& entry : items)
    {
        QByteArray npco(36, '\0');
        std::memcpy(npco.data(), &entry.second, 4);
        const QByteArray nameBytes = makeTes3FixedString(entry.first, 32);
        std::memcpy(npco.data() + 4, nameBytes.constData(), 32);
        addTes3Sub(rec, NAME('NPCO'), npco);
    }
    rec.parseComponents();
    data.tes3CollectionFor(NAME('CONT'))->add(rec);
}

void addTes3Npc(Data& data, const Tes3SpecItem& item)
{
    Tes3Record rec;
    initTes3NamedRecord(rec, NAME('NPC_'), data.nextTes3FormId(), item.editorId);
    addTes3Sub(rec, NAME('MODL'), makeZBytes(item.modelPath));
    addTes3Sub(rec, NAME('FNAM'), makeZBytes(item.fullName));
    addTes3Sub(rec, NAME('RNAM'), makeZBytes(QStringLiteral("Outlander")));
    addTes3Sub(rec, NAME('CNAM'), makeZBytes(QStringLiteral("Explorer")));
    QByteArray npdt(52, '\0');
    qint16 level = 5;
    std::memcpy(npdt.data() + 0, &level, 2);
    qint16 hp = (item.aggression >= 2) ? 120 : 100;
    std::memcpy(npdt.data() + 40, &hp, 2);
    addTes3Sub(rec, NAME('NPDT'), npdt);
    QByteArray aidt(12, '\0');
    aidt[0] = static_cast<char>(item.aggression);
    addTes3Sub(rec, NAME('AIDT'), aidt);
    rec.parseComponents();
    data.tes3CollectionFor(NAME('NPC_'))->add(rec);
}

void addTes3DialAndInfo(Data& data,
                        const QString& topicId,
                        const QString& infoId,
                        const QString& responseText,
                        const QString& scriptFragment)
{
    Tes3Record dial;
    initTes3NamedRecord(dial, NAME('DIAL'), data.nextTes3FormId(), topicId);
    QByteArray ddata(1, '\0');
    addTes3Sub(dial, NAME('DATA'), ddata);
    dial.parseComponents();
    data.tes3CollectionFor(NAME('DIAL'))->add(dial);

    Tes3Record info;
    info.blank();
    info.code = NAME('INFO');
    info.formId = data.nextTes3FormId();
    addTes3Sub(info, NAME('INAM'), makeZBytes(infoId));
    addTes3Sub(info, NAME('PNAM'), QByteArray(1, '\0'));
    addTes3Sub(info, NAME('NNAM'), QByteArray(1, '\0'));
    addTes3Sub(info, NAME('DATA'), QByteArray(12, '\0'));
    addTes3Sub(info, NAME('NAME'), makeZBytes(responseText));
    if (!scriptFragment.isEmpty())
        addTes3Sub(info, NAME('BNAM'), makeZBytes(scriptFragment));
    info.parseComponents();
    data.tes3CollectionFor(NAME('INFO'))->add(info);
}

void addTes3Scpt(Data& data, const QString& editorId, const QString& scriptText)
{
    Tes3Record rec;
    rec.blank();
    rec.code = NAME('SCPT');
    rec.formId = data.nextTes3FormId();
    rec.editorId = editorId;
    QByteArray schd(52, '\0');
    const QByteArray nm = makeTes3FixedString(editorId, 32);
    std::memcpy(schd.data(), nm.constData(), 32);
    const quint32 textSize = static_cast<quint32>(scriptText.toUtf8().size());
    std::memcpy(schd.data() + 44, &textSize, 4);
    addTes3Sub(rec, NAME('SCHD'), schd);
    addTes3Sub(rec, NAME('SCTX'), scriptText.toUtf8());
    rec.parseComponents();
    data.tes3CollectionFor(NAME('SCPT'))->add(rec);
}

void addTes3Glob(Data& data, const QString& editorId, float val)
{
    Tes3Record rec;
    initTes3NamedRecord(rec, NAME('GLOB'), data.nextTes3FormId(), editorId);
    addTes3Sub(rec, NAME('FNAM'), QByteArray("f", 1));
    QByteArray fltv(4, '\0');
    std::memcpy(fltv.data(), &val, 4);
    addTes3Sub(rec, NAME('FLTV'), fltv);
    rec.parseComponents();
    data.tes3CollectionFor(NAME('GLOB'))->add(rec);
}

void populateTes3(Data& data, const GameTemplateConfig& config, GameTemplateResult& result)
{
    if (config.kind == GameTemplateKind::BlankOriginal)
    {
        addTes3Stat(data, QStringLiteral("Starter_SanctumFloor"), QStringLiteral("meshes/openck_starter/keep_floor.nif"));
        Tes3Record cell;
        initTes3NamedRecord(cell, NAME('CELL'), data.nextTes3FormId(), QStringLiteral("Starter_Sanctum"));
        QByteArray cdata(12, '\0');
        quint32 cflags = 1;
        std::memcpy(cdata.data(), &cflags, 4);
        addTes3Sub(cell, NAME('DATA'), cdata);
        addTes3Sub(cell, NAME('AMBI'), QByteArray(16, '\0'));
        appendTes3CellPlacedRef(cell, 1, QStringLiteral("Starter_SanctumFloor"), 0.0f, 0.0f, 0.0f);
        cell.parseComponents();
        data.tes3CollectionFor(NAME('CELL'))->add(cell);
        result.startCellEditorId = QStringLiteral("Starter_Sanctum");
        result.ok = true;
        return;
    }

    const bool isFantasy = (config.kind == GameTemplateKind::FantasyRpgStarter);
    const QString hubCell = isFantasy ? QStringLiteral("Starter_SunforgeKeep") : QStringLiteral("Starter_OrbitalDeck");
    const QString dungeonCell = isFantasy ? QStringLiteral("Starter_IronvaultCatacomb") : QStringLiteral("Starter_ReactorCore");
    result.startCellEditorId = hubCell;

    // Statics
    addTes3Stat(data, QStringLiteral("Starter_KeepFloor"), QStringLiteral("meshes/openck_starter/keep_floor.nif"));
    addTes3Stat(data, QStringLiteral("Starter_KeepWall"), QStringLiteral("meshes/openck_starter/keep_wall.nif"));
    addTes3Stat(data, QStringLiteral("Starter_KeepPillar"), QStringLiteral("meshes/openck_starter/pillar.nif"));
    addTes3Stat(data,
                isFantasy ? QStringLiteral("Starter_SunforgeBeacon") : QStringLiteral("Starter_ReactorCoreProp"),
                isFantasy ? QStringLiteral("meshes/openck_starter/sunforge_beacon.nif") : QStringLiteral("meshes/openck_starter/reactor_core.nif"));

    // Doors
    const QString doorA = isFantasy ? QStringLiteral("Starter_KeepToCatacombDoor") : QStringLiteral("Starter_DeckToReactorDoor");
    const QString doorB = isFantasy ? QStringLiteral("Starter_CatacombToKeepDoor") : QStringLiteral("Starter_ReactorToDeckDoor");
    addTes3Door(data, doorA, isFantasy ? QStringLiteral("Ironvault Gate") : QStringLiteral("Reactor Airlock"), QStringLiteral("meshes/openck_starter/door_arch.nif"));
    addTes3Door(data, doorB, isFantasy ? QStringLiteral("Sunforge Ascent") : QStringLiteral("Command Airlock"), QStringLiteral("meshes/openck_starter/door_arch.nif"));

    // Weapons, Armor, Alchemy, Spells
    const QString weap1 = isFantasy ? QStringLiteral("Starter_SunsteelBlade") : QStringLiteral("Starter_PulseCarbine");
    const QString weap2 = isFantasy ? QStringLiteral("Starter_RuneboltArbalest") : QStringLiteral("Starter_PlasmaSidearm");
    const QString armo1 = isFantasy ? QStringLiteral("Starter_SunwardCuirass") : QStringLiteral("Starter_ExoRig");
    const QString alch1 = isFantasy ? QStringLiteral("Starter_VitalityDraught") : QStringLiteral("Starter_NanoMedkit");
    const QString spel1 = isFantasy ? QStringLiteral("Starter_SparkBolt") : QStringLiteral("Starter_ShieldSurge");
    const QString cont1 = isFantasy ? QStringLiteral("Starter_ArmoryChest") : QStringLiteral("Starter_SupplyLocker");
    const QString npc1 = isFantasy ? QStringLiteral("Starter_ElderAlaric") : QStringLiteral("Starter_CmdrVance");
    const QString npc2 = isFantasy ? QStringLiteral("Starter_MiraVarn") : QStringLiteral("Starter_SynthDrone01");
    const QString npc3 = isFantasy ? QStringLiteral("Starter_AshbladeRaider") : QStringLiteral("Starter_SynthCommander");

    addTes3Weap(data, { weap1, isFantasy ? QStringLiteral("Sunsteel Blade") : QStringLiteral("Pulse Carbine"),
                        isFantasy ? QStringLiteral("meshes/openck_starter/hero_blade.nif") : QStringLiteral("meshes/openck_starter/pulse_carbine.nif"),
                        3.5f, 120, 18, 0, 0 });
    addTes3Weap(data, { weap2, isFantasy ? QStringLiteral("Runebolt Arbalest") : QStringLiteral("Plasma Sidearm"),
                        isFantasy ? QStringLiteral("meshes/openck_starter/arbalest.nif") : QStringLiteral("meshes/openck_starter/plasma_sidearm.nif"),
                        4.5f, 160, 22, 0, 0 });
    addTes3Armo(data, { armo1, isFantasy ? QStringLiteral("Sunward Cuirass") : QStringLiteral("Vanguard Exo-Rig"),
                        isFantasy ? QStringLiteral("meshes/openck_starter/sunward_cuirass.nif") : QStringLiteral("meshes/openck_starter/exo_rig.nif"),
                        12.0f, 180, 25, 0, 0 });
    addTes3Alch(data, { alch1, isFantasy ? QStringLiteral("Vitality Draught") : QStringLiteral("Nano-Medkit"),
                        isFantasy ? QStringLiteral("meshes/openck_starter/potion_vial.nif") : QStringLiteral("meshes/openck_starter/med_injector.nif"),
                        0.5f, 35, 0, 0, 0 });
    addTes3Spel(data, { spel1, isFantasy ? QStringLiteral("Spark Bolt") : QStringLiteral("Shield Surge"),
                        QString(), 0.0f, 0, 0, 15, 0 });
    addTes3Cont(data, cont1,
                isFantasy ? QStringLiteral("Sunforge Armory Chest") : QStringLiteral("Orbital Supply Locker"),
                QStringLiteral("meshes/openck_starter/crate.nif"),
                { { weap1, 1 }, { armo1, 1 }, { alch1, 2 } });

    addTes3Npc(data, { npc1, isFantasy ? QStringLiteral("Elder Alaric") : QStringLiteral("Cmdr. Vance"),
                       QStringLiteral("meshes/openck_starter/npc_humanoid.nif"), 0, 0, 0, 0, 0 });
    addTes3Npc(data, { npc2, isFantasy ? QStringLiteral("Mira Varn") : QStringLiteral("Rogue Recon Drone"),
                       QStringLiteral("meshes/openck_starter/npc_humanoid.nif"), 0, 0, 0, 0, isFantasy ? quint8(0) : quint8(2) });
    addTes3Npc(data, { npc3, isFantasy ? QStringLiteral("Ashblade Marauder") : QStringLiteral("Rogue Unit Prime"),
                       QStringLiteral("meshes/openck_starter/npc_humanoid.nif"), 0, 0, 0, 0, 2 });

    // Dialogue + Script + Global
    const QString questId = isFantasy ? QStringLiteral("Starter_SunforgeTrial") : QStringLiteral("Starter_ReactorBreach");
    const QString globId = isFantasy ? QStringLiteral("Starter_TrialProgress") : QStringLiteral("Starter_CoreStabilized");
    const QString scptId = isFantasy ? QStringLiteral("Starter_BossWatcherScript") : QStringLiteral("Starter_ReactorMonitorScript");

    addTes3DialAndInfo(data,
                       QStringLiteral("Starter_Briefing"),
                       QStringLiteral("Starter_Info_01"),
                       isFantasy
                           ? QStringLiteral("Take the Sunsteel Blade and clear the Ashblade Marauder from the catacombs.")
                           : QStringLiteral("Take this Pulse Carbine and neutralize the Rogue Unit Prime in the Reactor Core."),
                       QStringLiteral("SetStage(\"%1\", 10)\nAddItem(\"%2\", 1)").arg(questId, weap1));

    addTes3Scpt(data, scptId,
                QStringLiteral("scn %1\nshort triggered\nbegin GameMode\nif (triggered == 0)\n    if (GetStage(\"%2\") == 10)\n        if (IsActorDead(\"%3\") == 1)\n            set triggered to 1\n            SetStage(\"%2\", 20)\n            SetGlobalValue(\"%4\", 1)\n            ShowMessage(\"Objective complete! Return to base.\")\n        endif\n    endif\nendif\nend")
                    .arg(scptId, questId, npc3, globId));
    addTes3Glob(data, globId, 0.0f);

    // Hub CELL
    {
        Tes3Record cell;
        initTes3NamedRecord(cell, NAME('CELL'), data.nextTes3FormId(), hubCell);
        QByteArray cdata(12, '\0');
        quint32 cflags = 1;
        std::memcpy(cdata.data(), &cflags, 4);
        addTes3Sub(cell, NAME('DATA'), cdata);
        addTes3Sub(cell, NAME('AMBI'), QByteArray(16, '\0'));
        quint32 refNum = 1;
        appendTes3CellPlacedRef(cell, refNum++, QStringLiteral("Starter_KeepFloor"), 0.0f, 0.0f, 0.0f);
        appendTes3CellPlacedRef(cell, refNum++, QStringLiteral("Starter_KeepWall"), 0.0f, 600.0f, 0.0f);
        appendTes3CellPlacedRef(cell, refNum++, QStringLiteral("Starter_KeepPillar"), -300.0f, 300.0f, 0.0f);
        appendTes3CellPlacedRef(cell, refNum++, QStringLiteral("Starter_KeepPillar"), 300.0f, 300.0f, 0.0f);
        appendTes3CellPlacedRef(cell, refNum++, npc1, 0.0f, 220.0f, 0.0f, 0.0f, 0.0f, kPi);
        appendTes3CellPlacedRef(cell, refNum++, cont1, 240.0f, 200.0f, 0.0f);
        appendTes3CellPlacedRef(cell, refNum++, doorA, 0.0f, 560.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                dungeonCell, 0.0f, -450.0f, 0.0f, 0.0f);
        cell.parseComponents();
        data.tes3CollectionFor(NAME('CELL'))->add(cell);
    }

    // Dungeon CELL
    {
        Tes3Record cell;
        initTes3NamedRecord(cell, NAME('CELL'), data.nextTes3FormId(), dungeonCell);
        QByteArray cdata(12, '\0');
        quint32 cflags = 1;
        std::memcpy(cdata.data(), &cflags, 4);
        addTes3Sub(cell, NAME('DATA'), cdata);
        addTes3Sub(cell, NAME('AMBI'), QByteArray(16, '\0'));
        quint32 refNum = 1;
        appendTes3CellPlacedRef(cell, refNum++, QStringLiteral("Starter_KeepFloor"), 0.0f, 0.0f, 0.0f);
        appendTes3CellPlacedRef(cell, refNum++, QStringLiteral("Starter_KeepWall"), 0.0f, 600.0f, 0.0f);
        appendTes3CellPlacedRef(cell, refNum++, npc3, 0.0f, 260.0f, 0.0f, 0.0f, 0.0f, kPi);
        appendTes3CellPlacedRef(cell, refNum++, doorB, 0.0f, -560.0f, 0.0f, 0.0f, 0.0f, kPi,
                                hubCell, 0.0f, 450.0f, 0.0f, kPi);
        cell.parseComponents();
        data.tes3CollectionFor(NAME('CELL'))->add(cell);
    }

    result.ok = true;
}

} // namespace

QStringList GameTemplate::supportedSchemaNames()
{
    return {
        QStringLiteral("Morrowind (TES3)"),
        QStringLiteral("Oblivion"),
        QStringLiteral("Skyrim"),
        QStringLiteral("Fallout4"),
        QStringLiteral("Starfield")
    };
}

GameFormat::Game GameTemplate::schemaFromIndex(int index)
{
    switch (index)
    {
    case 0: return GameFormat::Game::Morrowind;
    case 1: return GameFormat::Game::Oblivion;
    case 2: return GameFormat::Game::Skyrim;
    case 3: return GameFormat::Game::Fallout4;
    case 4: return GameFormat::Game::Starfield;
    default: return GameFormat::Game::Skyrim;
    }
}

QStringList GameTemplate::ensureStarterMeshes(const QString& dataDir,
                                               GameTemplateKind kind,
                                               QString* errorOut)
{
    QStringList created;
    if (dataDir.trimmed().isEmpty())
    {
        if (errorOut)
            *errorOut = QStringLiteral("Target Data directory is empty.");
        return created;
    }

    const QString meshRelDir = QStringLiteral("meshes/openck_starter");
    const QString meshAbsDir = QDir(dataDir).filePath(meshRelDir);
    if (!QDir().mkpath(meshAbsDir))
    {
        if (errorOut)
            *errorOut = QStringLiteral("Unable to create mesh directory '%1'.").arg(meshAbsDir);
        return created;
    }

    auto emitMesh = [&](const QString& fileName, const QVector<Nif::TriShape>& shapes) -> bool {
        const QString rel = meshRelDir + QLatin1Char('/') + fileName;
        const QString abs = QDir(dataDir).filePath(rel);
        if (!saveStarterNif(abs, fileName, shapes, errorOut))
            return false;
        created.append(rel);
        return true;
    };

    // Shared / structural meshes
    if (!emitMesh(QStringLiteral("keep_floor.nif"), {
            makeBoxShape(QStringLiteral("FloorSlab"), -600.0f, -600.0f, -20.0f, 600.0f, 600.0f, 0.0f,
                         {0.42f, 0.44f, 0.48f, 1.0f})
        }))
        return {};

    if (!emitMesh(QStringLiteral("keep_wall.nif"), {
            makeBoxShape(QStringLiteral("WallPanel"), -600.0f, -20.0f, 0.0f, 600.0f, 20.0f, 360.0f,
                         {0.52f, 0.50f, 0.47f, 1.0f})
        }))
        return {};

    if (!emitMesh(QStringLiteral("pillar.nif"), {
            makeBoxShape(QStringLiteral("Plinth"), -48.0f, -48.0f, 0.0f, 48.0f, 48.0f, 24.0f,
                         {0.40f, 0.40f, 0.44f, 1.0f}),
            makeCylinderShape(QStringLiteral("Shaft"), 0.0f, 0.0f, 24.0f, 336.0f, 30.0f, 8,
                              {0.56f, 0.55f, 0.52f, 1.0f}),
            makeBoxShape(QStringLiteral("Capital"), -48.0f, -48.0f, 336.0f, 48.0f, 48.0f, 360.0f,
                         {0.40f, 0.40f, 0.44f, 1.0f})
        }))
        return {};

    if (!emitMesh(QStringLiteral("door_arch.nif"), {
            makeBoxShape(QStringLiteral("LeftJamb"), -88.0f, -18.0f, 0.0f, -64.0f, 18.0f, 220.0f,
                         {0.36f, 0.38f, 0.42f, 1.0f}),
            makeBoxShape(QStringLiteral("RightJamb"), 64.0f, -18.0f, 0.0f, 88.0f, 18.0f, 220.0f,
                         {0.36f, 0.38f, 0.42f, 1.0f}),
            makeBoxShape(QStringLiteral("Lintel"), -92.0f, -20.0f, 220.0f, 92.0f, 20.0f, 250.0f,
                         {0.36f, 0.38f, 0.42f, 1.0f}),
            makeBoxShape(QStringLiteral("DoorLeaf"), -64.0f, -8.0f, 0.0f, 64.0f, 8.0f, 220.0f,
                         {0.58f, 0.36f, 0.18f, 1.0f})
        }))
        return {};

    if (!emitMesh(QStringLiteral("crate.nif"), {
            makeBoxShape(QStringLiteral("ChestBody"), -44.0f, -26.0f, 0.0f, 44.0f, 26.0f, 38.0f,
                         {0.46f, 0.30f, 0.16f, 1.0f}),
            makeBoxShape(QStringLiteral("ChestLid"), -46.0f, -28.0f, 38.0f, 46.0f, 28.0f, 52.0f,
                         {0.72f, 0.56f, 0.22f, 1.0f})
        }))
        return {};

    if (!emitMesh(QStringLiteral("npc_humanoid.nif"), {
            makeBoxShape(QStringLiteral("LeftLeg"), -16.0f, -9.0f, 0.0f, -3.0f, 9.0f, 80.0f,
                         {0.24f, 0.26f, 0.34f, 1.0f}),
            makeBoxShape(QStringLiteral("RightLeg"), 3.0f, -9.0f, 0.0f, 16.0f, 9.0f, 80.0f,
                         {0.24f, 0.26f, 0.34f, 1.0f}),
            makeBoxShape(QStringLiteral("Torso"), -22.0f, -12.0f, 80.0f, 22.0f, 12.0f, 142.0f,
                         {0.32f, 0.44f, 0.62f, 1.0f}),
            makeBoxShape(QStringLiteral("LeftArm"), -34.0f, -8.0f, 86.0f, -22.0f, 8.0f, 140.0f,
                         {0.32f, 0.44f, 0.62f, 1.0f}),
            makeBoxShape(QStringLiteral("RightArm"), 22.0f, -8.0f, 86.0f, 34.0f, 8.0f, 140.0f,
                         {0.32f, 0.44f, 0.62f, 1.0f}),
            makeCylinderShape(QStringLiteral("Head"), 0.0f, 0.0f, 142.0f, 172.0f, 13.0f, 8,
                              {0.82f, 0.68f, 0.56f, 1.0f})
        }))
        return {};

    if (kind == GameTemplateKind::FantasyRpgStarter)
    {
        if (!emitMesh(QStringLiteral("hero_blade.nif"), {
                makeBoxShape(QStringLiteral("Grip"), -3.0f, -3.0f, -18.0f, 3.0f, 3.0f, 0.0f,
                             {0.35f, 0.20f, 0.10f, 1.0f}),
                makeBoxShape(QStringLiteral("Crossguard"), -14.0f, -4.0f, 0.0f, 14.0f, 4.0f, 5.0f,
                             {0.85f, 0.68f, 0.24f, 1.0f}),
                makeBoxShape(QStringLiteral("Blade"), -4.0f, -1.5f, 5.0f, 4.0f, 1.5f, 78.0f,
                             {0.82f, 0.86f, 0.92f, 1.0f})
            }))
            return {};

        if (!emitMesh(QStringLiteral("arbalest.nif"), {
                makeBoxShape(QStringLiteral("Stock"), -4.0f, -32.0f, -4.0f, 4.0f, 24.0f, 4.0f,
                             {0.44f, 0.26f, 0.14f, 1.0f}),
                makeBoxShape(QStringLiteral("Prod"), -32.0f, 18.0f, -2.0f, 32.0f, 26.0f, 3.0f,
                             {0.62f, 0.66f, 0.72f, 1.0f})
            }))
            return {};

        if (!emitMesh(QStringLiteral("silver_bolt.nif"), {
                makeCylinderShape(QStringLiteral("Shaft"), 0.0f, 0.0f, -12.0f, 12.0f, 1.2f, 6,
                                  {0.84f, 0.86f, 0.90f, 1.0f}),
                makeBoxShape(QStringLiteral("Tip"), -2.2f, -2.2f, 12.0f, 2.2f, 2.2f, 18.0f,
                             {0.92f, 0.94f, 1.0f, 1.0f})
            }))
            return {};

        if (!emitMesh(QStringLiteral("sunward_cuirass.nif"), {
                makeBoxShape(QStringLiteral("Breastplate"), -22.0f, -14.0f, 0.0f, 22.0f, 14.0f, 48.0f,
                             {0.76f, 0.62f, 0.26f, 1.0f}),
                makeBoxShape(QStringLiteral("LeftPauldron"), -32.0f, -12.0f, 36.0f, -20.0f, 12.0f, 52.0f,
                             {0.68f, 0.54f, 0.22f, 1.0f}),
                makeBoxShape(QStringLiteral("RightPauldron"), 20.0f, -12.0f, 36.0f, 32.0f, 12.0f, 52.0f,
                             {0.68f, 0.54f, 0.22f, 1.0f})
            }))
            return {};

        if (!emitMesh(QStringLiteral("potion_vial.nif"), {
                makeCylinderShape(QStringLiteral("Flask"), 0.0f, 0.0f, 0.0f, 16.0f, 7.0f, 8,
                                  {0.85f, 0.20f, 0.24f, 1.0f}),
                makeCylinderShape(QStringLiteral("Neck"), 0.0f, 0.0f, 16.0f, 22.0f, 3.0f, 8,
                                  {0.75f, 0.85f, 0.92f, 1.0f})
            }))
            return {};

        if (!emitMesh(QStringLiteral("sunforge_beacon.nif"), {
                makeBoxShape(QStringLiteral("Pedestal"), -36.0f, -36.0f, 0.0f, 36.0f, 36.0f, 80.0f,
                             {0.34f, 0.34f, 0.38f, 1.0f}),
                makeCylinderShape(QStringLiteral("BeaconCore"), 0.0f, 0.0f, 80.0f, 160.0f, 18.0f, 6,
                                  {1.0f, 0.72f, 0.20f, 1.0f})
            }))
            return {};
    }
    else if (kind == GameTemplateKind::SciFiShooterStarter)
    {
        if (!emitMesh(QStringLiteral("pulse_carbine.nif"), {
                makeBoxShape(QStringLiteral("Receiver"), -4.0f, -24.0f, -5.0f, 4.0f, 18.0f, 6.0f,
                             {0.24f, 0.28f, 0.34f, 1.0f}),
                makeCylinderShape(QStringLiteral("Barrel"), 0.0f, 26.0f, 0.0f, 4.0f, 2.5f, 8,
                                  {0.20f, 0.78f, 0.95f, 1.0f}),
                makeBoxShape(QStringLiteral("Magazine"), -3.0f, 2.0f, -18.0f, 3.0f, 10.0f, -5.0f,
                             {0.35f, 0.40f, 0.46f, 1.0f})
            }))
            return {};

        if (!emitMesh(QStringLiteral("plasma_sidearm.nif"), {
                makeBoxShape(QStringLiteral("Grip"), -2.5f, -10.0f, -12.0f, 2.5f, -2.0f, 0.0f,
                             {0.20f, 0.22f, 0.26f, 1.0f}),
                makeBoxShape(QStringLiteral("Slide"), -3.0f, -10.0f, 0.0f, 3.0f, 16.0f, 7.0f,
                             {0.30f, 0.85f, 0.62f, 1.0f})
            }))
            return {};

        if (!emitMesh(QStringLiteral("ammo_cell.nif"), {
                makeCylinderShape(QStringLiteral("CellBody"), 0.0f, 0.0f, 0.0f, 14.0f, 5.0f, 8,
                                  {0.18f, 0.82f, 0.92f, 1.0f}),
                makeBoxShape(QStringLiteral("TopCap"), -5.0f, -5.0f, 14.0f, 5.0f, 5.0f, 17.0f,
                             {0.32f, 0.34f, 0.38f, 1.0f})
            }))
            return {};

        if (!emitMesh(QStringLiteral("exo_rig.nif"), {
                makeBoxShape(QStringLiteral("ChestRig"), -22.0f, -14.0f, 0.0f, 22.0f, 14.0f, 48.0f,
                             {0.34f, 0.42f, 0.50f, 1.0f}),
                makeBoxShape(QStringLiteral("ThrusterPack"), -16.0f, -22.0f, 14.0f, 16.0f, -14.0f, 44.0f,
                             {0.22f, 0.72f, 0.90f, 1.0f})
            }))
            return {};

        if (!emitMesh(QStringLiteral("med_injector.nif"), {
                makeCylinderShape(QStringLiteral("Barrel"), 0.0f, 0.0f, 0.0f, 18.0f, 4.0f, 8,
                                  {0.90f, 0.94f, 0.96f, 1.0f}),
                makeBoxShape(QStringLiteral("MedStripe"), -4.5f, -4.5f, 6.0f, 4.5f, 4.5f, 12.0f,
                             {0.20f, 0.88f, 0.45f, 1.0f})
            }))
            return {};

        if (!emitMesh(QStringLiteral("reactor_core.nif"), {
                makeCylinderShape(QStringLiteral("BaseRing"), 0.0f, 0.0f, 0.0f, 30.0f, 70.0f, 12,
                                  {0.28f, 0.30f, 0.36f, 1.0f}),
                makeCylinderShape(QStringLiteral("EnergyColumn"), 0.0f, 0.0f, 30.0f, 220.0f, 32.0f, 12,
                                  {0.20f, 0.85f, 1.0f, 1.0f}),
                makeCylinderShape(QStringLiteral("TopRing"), 0.0f, 0.0f, 220.0f, 250.0f, 70.0f, 12,
                                  {0.28f, 0.30f, 0.36f, 1.0f})
            }))
            return {};
    }

    return created;
}

GameTemplateResult GameTemplate::populateData(Data& data,
                                              const GameTemplateConfig& config,
                                              QStringList* generatedMeshesOut)
{
    GameTemplateResult result;
    const QString author = config.author.isEmpty() ? QStringLiteral("OpenCK Creator") : config.author;

    const QString meshTargetDir = !config.outputDataDir.isEmpty()
        ? config.outputDataDir
        : data.getPaths().dataDir.absolutePath();
    if (!meshTargetDir.isEmpty())
    {
        QString meshErr;
        result.generatedMeshes = ensureStarterMeshes(meshTargetDir, config.kind, &meshErr);
        if (result.generatedMeshes.isEmpty() && !meshErr.isEmpty())
        {
            result.error = meshErr;
            return result;
        }
        if (generatedMeshesOut)
            *generatedMeshesOut = result.generatedMeshes;
    }

    data.configureNewFile(config.schemaFormat, {}, author, 0x00000800u);

    if (config.schemaFormat == GameFormat::Game::Morrowind)
    {
        populateTes3(data, config, result);
        return result;
    }

    quint32 nextId = 0x00000800u;

    if (config.kind == GameTemplateKind::BlankOriginal)
    {
        StatRecord floorStat;
        floorStat.blank();
        floorStat.formId = nextId++;
        floorStat.editorId = QStringLiteral("Starter_SanctumFloor");
        floorStat.modelPath = QStringLiteral("meshes/openck_starter/keep_floor.nif");
        data.addStat(floorStat);

        CellRecord cell;
        cell.blank();
        cell.formId = nextId++;
        cell.editorId = QStringLiteral("Starter_Sanctum");
        cell.cellName = QStringLiteral("Starter Sanctum");
        cell.hasFull = true;
        cell.flags = 0x0001;
        cell.hasData = true;
        data.addCell(cell);

        addPlacedRef(data, nextId, cell.formId,
                     QStringLiteral("Starter_SanctumFloorRef"), floorStat.formId,
                     0.0f, 0.0f, 0.0f);

        result.startCellEditorId = cell.editorId;
        result.ok = true;
        return result;
    }

    const bool isFantasy = (config.kind == GameTemplateKind::FantasyRpgStarter);

    // 1. Statics
    auto addStat = [&](const QString& edid, const QString& nif) -> quint32 {
        StatRecord s;
        s.blank();
        s.formId = nextId++;
        s.editorId = edid;
        s.modelPath = nif;
        data.addStat(s);
        return s.formId;
    };

    const quint32 floorId = addStat(QStringLiteral("Starter_KeepFloor"),
                                    QStringLiteral("meshes/openck_starter/keep_floor.nif"));
    const quint32 wallId = addStat(QStringLiteral("Starter_KeepWall"),
                                   QStringLiteral("meshes/openck_starter/keep_wall.nif"));
    const quint32 pillarId = addStat(QStringLiteral("Starter_KeepPillar"),
                                     QStringLiteral("meshes/openck_starter/pillar.nif"));
    const quint32 focalPropId = addStat(
        isFantasy ? QStringLiteral("Starter_SunforgeBeacon") : QStringLiteral("Starter_ReactorCoreProp"),
        isFantasy ? QStringLiteral("meshes/openck_starter/sunforge_beacon.nif") : QStringLiteral("meshes/openck_starter/reactor_core.nif"));

    // 2. Doors
    auto addDoor = [&](const QString& edid, const QString& full) -> quint32 {
        DoorRecord d;
        d.blank();
        d.formId = nextId++;
        d.editorId = edid;
        d.fullName = full;
        d.modelPath = QStringLiteral("meshes/openck_starter/door_arch.nif");
        d.hasEdid = true;
        setFullAndModel(d.components, d.fullName, d.modelPath);
        data.getDoorCollection().add(d);
        return d.formId;
    };

    const quint32 doorAId = addDoor(
        isFantasy ? QStringLiteral("Starter_KeepToCatacombDoor") : QStringLiteral("Starter_DeckToReactorDoor"),
        isFantasy ? QStringLiteral("Ironvault Gate") : QStringLiteral("Reactor Airlock"));
    const quint32 doorBId = addDoor(
        isFantasy ? QStringLiteral("Starter_CatacombToKeepDoor") : QStringLiteral("Starter_ReactorToDeckDoor"),
        isFantasy ? QStringLiteral("Sunforge Ascent") : QStringLiteral("Command Airlock"));

    // 3. Ammo
    auto addAmmo = [&](const QString& edid, const QString& full, const QString& nif, float dmg, quint32 val) -> quint32 {
        AmmoRecord a;
        a.blank();
        a.formId = nextId++;
        a.editorId = edid;
        a.fullName = full;
        a.modelPath = nif;
        a.speed = 3200.0f;
        a.weight = 0.05f;
        a.value = val;
        a.damage = dmg;
        a.dataSize = 20;
        setFullAndModel(a.components, full, nif);
        data.getAmmoCollection().add(a);
        return a.formId;
    };

    const quint32 ammoId = addAmmo(
        isFantasy ? QStringLiteral("Starter_SilverBolt") : QStringLiteral("Starter_FusionCell"),
        isFantasy ? QStringLiteral("Silver Bolt") : QStringLiteral("Fusion Cell"),
        isFantasy ? QStringLiteral("meshes/openck_starter/silver_bolt.nif") : QStringLiteral("meshes/openck_starter/ammo_cell.nif"),
        isFantasy ? 8.0f : 10.0f,
        isFantasy ? 4u : 6u);

    // 4. Weapons
    auto addWeap = [&](const QString& edid, const QString& full, const QString& nif,
                       quint32 weapType, float dmg, float spd, float reach, float wt, quint32 val) -> quint32 {
        WeaponRecord w;
        w.blank();
        w.formId = nextId++;
        w.editorId = edid;
        w.fullName = full;
        w.modelPath = nif;
        w.weaponType = weapType;
        w.damage = dmg;
        w.speed = spd;
        w.reach = reach;
        w.weight = wt;
        w.value = val;
        w.hasEdid = true;
        w.hasData = true;
        // Preserve damage inside DNAM raw subrecord for TES4/Skyrim round-trip
        QByteArray dnam(12, '\0');
        quint16 dmgU16 = static_cast<quint16>(dmg);
        std::memcpy(dnam.data() + 0, &dmgU16, 2);
        std::memcpy(dnam.data() + 4, &ammoId, 4);
        w.rawSubRecords.append(RawSubRecord{ NAME('DNAM'), dnam });
        data.addWeapon(w);
        return w.formId;
    };

    const quint32 weap1Id = addWeap(
        isFantasy ? QStringLiteral("Starter_SunsteelBlade") : QStringLiteral("Starter_PulseCarbine"),
        isFantasy ? QStringLiteral("Sunsteel Blade") : QStringLiteral("Pulse Carbine"),
        isFantasy ? QStringLiteral("meshes/openck_starter/hero_blade.nif") : QStringLiteral("meshes/openck_starter/pulse_carbine.nif"),
        isFantasy ? 1u : 5u,
        isFantasy ? 18.0f : 22.0f,
        1.2f,
        isFantasy ? 1.1f : 32.0f,
        isFantasy ? 3.5f : 4.2f,
        isFantasy ? 120u : 240u);

    const quint32 weap2Id = addWeap(
        isFantasy ? QStringLiteral("Starter_RuneboltArbalest") : QStringLiteral("Starter_PlasmaSidearm"),
        isFantasy ? QStringLiteral("Runebolt Arbalest") : QStringLiteral("Plasma Sidearm"),
        isFantasy ? QStringLiteral("meshes/openck_starter/arbalest.nif") : QStringLiteral("meshes/openck_starter/plasma_sidearm.nif"),
        5u,
        isFantasy ? 24.0f : 18.0f,
        1.0f,
        35.0f,
        isFantasy ? 4.8f : 2.2f,
        isFantasy ? 180u : 150u);

    // 5. Armor
    auto addArmo = [&](const QString& edid, const QString& full, const QString& nif,
                       quint32 rating, float wt, quint32 val) -> quint32 {
        ArmorRecord ar;
        ar.blank();
        ar.formId = nextId++;
        ar.editorId = edid;
        ar.fullName = full;
        ar.modelPath = nif;
        ar.armorRating = rating;
        ar.weight = wt;
        ar.value = val;
        ar.hasEdid = true;
        ar.hasDnam = true;
        ar.dnamWidth = 4;
        ar.hasData = true;
        data.addArmor(ar);
        return ar.formId;
    };

    const quint32 armorId = addArmo(
        isFantasy ? QStringLiteral("Starter_SunwardCuirass") : QStringLiteral("Starter_ExoRig"),
        isFantasy ? QStringLiteral("Sunward Cuirass") : QStringLiteral("Vanguard Exo-Rig"),
        isFantasy ? QStringLiteral("meshes/openck_starter/sunward_cuirass.nif") : QStringLiteral("meshes/openck_starter/exo_rig.nif"),
        isFantasy ? 25u : 30u,
        12.0f,
        220u);

    // 6. Alchemy
    auto addAlch = [&](const QString& edid, const QString& full, const QString& nif,
                       float wt, quint32 val) -> quint32 {
        AlchRecord al;
        al.blank();
        al.formId = nextId++;
        al.editorId = edid;
        al.modelPath = nif;
        al.weight = wt;
        al.value = val;
        al.hasEdid = true;
        al.hasData = true;
        al.dataFields = 2;
        al.rawSubRecords.append(RawSubRecord{ NAME('FULL'), makeZBytes(full) });
        data.addAlch(al);
        return al.formId;
    };

    const quint32 alch1Id = addAlch(
        isFantasy ? QStringLiteral("Starter_VitalityDraught") : QStringLiteral("Starter_NanoMedkit"),
        isFantasy ? QStringLiteral("Vitality Draught") : QStringLiteral("Nano-Medkit"),
        isFantasy ? QStringLiteral("meshes/openck_starter/potion_vial.nif") : QStringLiteral("meshes/openck_starter/med_injector.nif"),
        0.5f, 35u);

    quint32 alch2Id = 0;
    if (isFantasy)
    {
        alch2Id = addAlch(QStringLiteral("Starter_AetherElixir"),
                          QStringLiteral("Aether Elixir"),
                          QStringLiteral("meshes/openck_starter/potion_vial.nif"),
                          0.5f, 40u);
    }

    // 7. Spells
    auto addSpel = [&](const QString& edid, const QString& full, quint32 cost, quint32 spellType) -> quint32 {
        SpellRecord sp;
        sp.blank();
        sp.formId = nextId++;
        sp.editorId = edid;
        sp.fullName = full;
        sp.cost = cost;
        sp.spellType = spellType;
        sp.hasSpit = true;
        data.addSpell(sp);
        return sp.formId;
    };

    const quint32 spell1Id = addSpel(
        isFantasy ? QStringLiteral("Starter_SparkBolt") : QStringLiteral("Starter_ShieldSurge"),
        isFantasy ? QStringLiteral("Spark Bolt") : QStringLiteral("Shield Surge"),
        isFantasy ? 15u : 18u,
        0u);

    if (isFantasy)
    {
        addSpel(QStringLiteral("Starter_MendLight"),
                QStringLiteral("Mend Light"),
                12u, 0u);
    }

    // 8. Container (CONT + CNTO)
    const quint32 contId = [&]() -> quint32 {
        ContRecord c;
        c.blank();
        c.formId = nextId++;
        c.editorId = isFantasy ? QStringLiteral("Starter_ArmoryChest") : QStringLiteral("Starter_SupplyLocker");
        c.modelPath = QStringLiteral("meshes/openck_starter/crate.nif");
        c.flags = 0;
        const QString contFull = isFantasy ? QStringLiteral("Sunforge Armory Chest") : QStringLiteral("Orbital Supply Locker");
        c.rawSubRecords.append(RawSubRecord{ NAME('FULL'), makeZBytes(contFull) });

        auto* tc = static_cast<tescomponents::TESContainer_Component*>(
            c.components.findByName(QStringLiteral("TESContainer")));
        if (tc)
        {
            tc->items.append({ weap1Id, 1 });
            if (isFantasy)
            {
                tc->items.append({ armorId, 1 });
                tc->items.append({ alch1Id, 2 });
            }
            else
            {
                tc->items.append({ ammoId, 24 });
                tc->items.append({ alch1Id, 2 });
            }
            c.inventoryControl = static_cast<quint32>(tc->items.size());
        }

        c.loadOrder.append(NAME('EDID'));
        c.loadOrder.append(NAME('FULL'));
        c.loadOrder.append(NAME('MODL'));
        c.loadOrder.append(NAME('FNAM'));
        c.loadOrder.append(NAME('DATA'));
        c.loadOrder.append(NAME('COCT'));
        if (tc)
        {
            for (int i = 0; i < tc->items.size(); ++i)
                c.loadOrder.append(NAME('CNTO'));
        }
        data.addCont(c);
        return c.formId;
    }();

    // 9. NPCs
    auto addNpc = [&](const QString& edid, const QString& full, quint8 aggression,
                      quint32 hp, quint32 level, const QVector<quint32>& items, quint32 spellId) -> quint32 {
        NpcRecord npc;
        npc.blank();
        npc.formId = nextId++;
        npc.editorId = edid;
        npc.fullName = full;
        npc.level = level;
        npc.acbs.level = static_cast<qint16>(level);
        npc.acbs.speedMult = 100;
        npc.health = hp;
        npc.magicka = 80;
        npc.stamina = 100;
        npc.inventoryItems = items;
        if (spellId != 0)
            npc.spells.append(spellId);
        setNpcAggression(npc, aggression);
        npc.rawSubRecords.append(RawSubRecord{
            NAME('MODL'),
            makeZBytes(QStringLiteral("meshes/openck_starter/npc_humanoid.nif"))
        });
        data.addNpc(npc);
        return npc.formId;
    };

    const quint32 mentorNpcId = addNpc(
        isFantasy ? QStringLiteral("Starter_ElderAlaric") : QStringLiteral("Starter_CmdrVance"),
        isFantasy ? QStringLiteral("Elder Alaric") : QStringLiteral("Cmdr. Vance"),
        0, 150, 10, { weap1Id }, spell1Id);

    const quint32 secondNpcId = addNpc(
        isFantasy ? QStringLiteral("Starter_MiraVarn") : QStringLiteral("Starter_SynthDrone01"),
        isFantasy ? QStringLiteral("Mira Varn") : QStringLiteral("Rogue Recon Drone"),
        isFantasy ? 0 : 2, isFantasy ? 120 : 60, isFantasy ? 8 : 3,
        { isFantasy ? weap2Id : ammoId }, 0);

    const quint32 bossNpcId = addNpc(
        isFantasy ? QStringLiteral("Starter_AshbladeRaider") : QStringLiteral("Starter_SynthCommander"),
        isFantasy ? QStringLiteral("Ashblade Marauder") : QStringLiteral("Rogue Unit Prime"),
        2, 110, 6, { weap1Id }, 0);

    // 10. Global Variable (GLOB)
    const quint32 globId = [&]() -> quint32 {
        GlobalVariable g;
        g.blank();
        g.formId = nextId++;
        g.editorId = isFantasy ? QStringLiteral("Starter_TrialProgress") : QStringLiteral("Starter_CoreStabilized");
        g.constant = false;
        g.hasType = true;
        g.value.setFloat(0.0f);
        data.addGlobVar(g);
        return g.formId;
    }();
    Q_UNUSED(globId);

    // 11. Quest (QUST)
    const QString questEdid = isFantasy ? QStringLiteral("Starter_SunforgeTrial") : QStringLiteral("Starter_ReactorBreach");
    const quint32 questId = [&]() -> quint32 {
        QuestRecord q;
        q.blank();
        q.formId = nextId++;
        q.editorId = questEdid;
        q.questName = isFantasy ? QStringLiteral("Trial of the Sunforge") : QStringLiteral("Contain the Reactor Breach");
        q.questDesc = isFantasy
            ? QStringLiteral("Speak with Elder Alaric and defeat the Ashblade Marauder in Ironvault Catacomb.")
            : QStringLiteral("Report to Cmdr. Vance and neutralize Rogue Unit Prime in the Reactor Core.");
        q.hasEdid = true;
        q.stageIds = { 0u, 10u, 20u, 30u };
        q.stageFlags = { 0, 0, 0, 1 };
        q.stageDescriptions = {
            QStringLiteral("Speak with the hub commander to begin."),
            isFantasy ? QStringLiteral("Enter Ironvault Catacomb and defeat the Ashblade Marauder.")
                      : QStringLiteral("Enter the Reactor Core and neutralize Rogue Unit Prime."),
            isFantasy ? QStringLiteral("Return to Elder Alaric at Sunforge Keep.")
                      : QStringLiteral("Return to Cmdr. Vance on the Orbital Command Deck."),
            QStringLiteral("Quest completed.")
        };
        data.addQuest(q);
        return q.formId;
    }();

    // 12. Dialogue (DIAL -> INFO + CTDA + scriptFragment)
    auto addDialTopic = [&](const QString& dialEdid,
                            const QString& topicText,
                            const QString& infoEdid,
                            const QString& responseText,
                            const CtdaCondition& cond,
                            const QString& fragment) {
        const quint32 dialFormId = nextId++;
        const quint32 infoFormId = nextId++;

        InfoRecord info;
        info.blank();
        info.formId = infoFormId;
        info.editorId = infoEdid;
        info.responseText = responseText;
        info.hasCnam = true;
        info.targetId = mentorNpcId;
        info.hasTloi = true;
        info.conditions.append(cond);
        info.scriptFragment = fragment;
        data.addInfo(info);

        DialRecord dial;
        dial.blank();
        dial.formId = dialFormId;
        dial.editorId = dialEdid;
        dial.topicName = topicText;
        dial.hasEdid = true;
        dial.hasInam = true;
        dial.responseIds.append(infoFormId);
        data.addDial(dial);

        data.setInfoParentDial(infoFormId, dialFormId);
    };

    addDialTopic(
        isFantasy ? QStringLiteral("Starter_GreetingTopic") : QStringLiteral("Starter_CommandBriefingTopic"),
        isFantasy ? QStringLiteral("Greetings, initiate") : QStringLiteral("Status report, Commander"),
        QStringLiteral("Starter_InfoBriefing"),
        isFantasy
            ? QStringLiteral("Welcome to Sunforge Keep! Take this Sunsteel Blade, enter Ironvault Catacomb, and defeat the Ashblade Marauder.")
            : QStringLiteral("Reactor Core is compromised! Take this Pulse Carbine and Fusion Cells, enter the Reactor Core, and neutralize Rogue Unit Prime."),
        makeGetStageCondition(questId, CtdaCondition::Comparison::EqualTo, 0.0f),
        isFantasy
            ? QStringLiteral("SetStage(\"Starter_SunforgeTrial\", 10)\nAddItem(\"Starter_SunsteelBlade\", 1)")
            : QStringLiteral("SetStage(\"Starter_ReactorBreach\", 10)\nAddItem(\"Starter_PulseCarbine\", 1)\nAddItem(\"Starter_FusionCell\", 24)"));

    addDialTopic(
        isFantasy ? QStringLiteral("Starter_StatusTopic") : QStringLiteral("Starter_ReactorStatusTopic"),
        isFantasy ? QStringLiteral("What is my task?") : QStringLiteral("Repeat my orders"),
        QStringLiteral("Starter_InfoStatus"),
        isFantasy
            ? QStringLiteral("Head through the Ironvault Gate and defeat the Ashblade Marauder.")
            : QStringLiteral("Proceed through the Reactor Airlock and eliminate Rogue Unit Prime."),
        makeGetStageCondition(questId, CtdaCondition::Comparison::EqualTo, 10.0f),
        QString());

    addDialTopic(
        isFantasy ? QStringLiteral("Starter_TurnInTopic") : QStringLiteral("Starter_ReactorReportTopic"),
        isFantasy ? QStringLiteral("The Marauder is defeated") : QStringLiteral("The Reactor Core is clear"),
        QStringLiteral("Starter_InfoTurnIn"),
        isFantasy
            ? QStringLiteral("Well fought, initiate! Sunforge Keep owes you a great debt.")
            : QStringLiteral("Outstanding work. The Orbital Deck and Reactor Core are secure."),
        makeGetStageCondition(questId, CtdaCondition::Comparison::EqualTo, 20.0f),
        isFantasy
            ? QStringLiteral("SetStage(\"Starter_SunforgeTrial\", 30)\nShowMessage(\"Victory! The Sunforge stands secure.\")")
            : QStringLiteral("SetStage(\"Starter_ReactorBreach\", 30)\nShowMessage(\"Reactor Core stabilized. Orbital Deck secure.\")"));

    // 13. Script (SCPT)
    {
        ScriptRecord scpt;
        scpt.blank();
        scpt.formId = nextId++;
        scpt.editorId = isFantasy ? QStringLiteral("Starter_BossWatcherScript") : QStringLiteral("Starter_ReactorMonitorScript");
        const QString bossEdid = isFantasy ? QStringLiteral("Starter_AshbladeRaider") : QStringLiteral("Starter_SynthCommander");
        const QString globEdid = isFantasy ? QStringLiteral("Starter_TrialProgress") : QStringLiteral("Starter_CoreStabilized");
        const QString msgText = isFantasy
            ? QStringLiteral("The Ashblade Marauder is defeated! Return to Elder Alaric.")
            : QStringLiteral("Rogue Unit Prime neutralized! Report back to Cmdr. Vance.");
        scpt.scriptText = QStringLiteral(
            "scn %1\n"
            "short triggered\n"
            "begin GameMode\n"
            "if (triggered == 0)\n"
            "    if (GetStage(\"%2\") == 10)\n"
            "        if (IsActorDead(\"%3\") == 1)\n"
            "            set triggered to 1\n"
            "            SetStage(\"%2\", 20)\n"
            "            SetGlobalValue(\"%4\", 1)\n"
            "            ShowMessage(\"%5\")\n"
            "        endif\n"
            "    endif\n"
            "endif\n"
            "end")
            .arg(scpt.editorId, questEdid, bossEdid, globEdid, msgText);
        data.getScptCollection().add(scpt);
    }

    // 14. Cells & Placed References (CELL + REFR + bi-directional XTEL)
    CellRecord hubCell;
    hubCell.blank();
    hubCell.formId = nextId++;
    hubCell.editorId = isFantasy ? QStringLiteral("Starter_SunforgeKeep") : QStringLiteral("Starter_OrbitalDeck");
    hubCell.cellName = isFantasy ? QStringLiteral("Sunforge Keep") : QStringLiteral("Orbital Command Deck");
    hubCell.hasFull = true;
    hubCell.flags = 0x0001;
    hubCell.hasData = true;
    data.addCell(hubCell);

    CellRecord dungeonCell;
    dungeonCell.blank();
    dungeonCell.formId = nextId++;
    dungeonCell.editorId = isFantasy ? QStringLiteral("Starter_IronvaultCatacomb") : QStringLiteral("Starter_ReactorCore");
    dungeonCell.cellName = isFantasy ? QStringLiteral("Ironvault Catacomb") : QStringLiteral("Reactor Core Bay");
    dungeonCell.hasFull = true;
    dungeonCell.flags = 0x0001;
    dungeonCell.hasData = true;
    data.addCell(dungeonCell);

    const quint32 hubDoorRefId = nextId++;
    const quint32 dungeonDoorRefId = nextId++;

    // Hub geometry + actors + chest + items + portal door
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubFloorRef"), floorId, 0.0f, 0.0f, 0.0f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubWallNRef"), wallId, 0.0f, 600.0f, 0.0f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubWallSRef"), wallId, 0.0f, -600.0f, 0.0f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubWallERef"), wallId, 600.0f, 0.0f, 0.0f, 0.0f, 0.0f, kPi * 0.5f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubWallWRef"), wallId, -600.0f, 0.0f, 0.0f, 0.0f, 0.0f, kPi * 0.5f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubPillarNWRef"), pillarId, -300.0f, 300.0f, 0.0f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubPillarNERef"), pillarId, 300.0f, 300.0f, 0.0f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubPillarSWRef"), pillarId, -300.0f, -300.0f, 0.0f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubPillarSERef"), pillarId, 300.0f, -300.0f, 0.0f);
    if (isFantasy)
        addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubBeaconRef"), focalPropId, 0.0f, 360.0f, 0.0f);

    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_MentorNpcRef"), mentorNpcId, 0.0f, 220.0f, 0.0f, 0.0f, 0.0f, kPi);
    if (isFantasy)
        addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_QuartermasterRef"), secondNpcId, -220.0f, 180.0f, 0.0f, 0.0f, 0.0f, kPi * 0.75f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubChestRef"), contId, 240.0f, 200.0f, 0.0f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubWeaponPickupRef"), weap1Id, 140.0f, 120.0f, 20.0f);
    addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubPotionPickupRef"), alch1Id, 180.0f, 120.0f, 10.0f);
    if (alch2Id != 0)
        addPlacedRef(data, nextId, hubCell.formId, QStringLiteral("Starter_HubElixirPickupRef"), alch2Id, 210.0f, 120.0f, 10.0f);

    addPlacedRef(data, nextId, hubCell.formId,
                 QStringLiteral("Starter_HubToDungeonDoorRef"), doorAId,
                 0.0f, 560.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f,
                 makeXtelPayload(dungeonDoorRefId, 0.0f, -450.0f, 0.0f, 0.0f, 0.0f, 0.0f),
                 hubDoorRefId);

    // Dungeon geometry + enemies + loot + return portal door
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonFloorRef"), floorId, 0.0f, 0.0f, 0.0f);
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonWallNRef"), wallId, 0.0f, 600.0f, 0.0f);
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonWallSRef"), wallId, 0.0f, -600.0f, 0.0f);
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonWallERef"), wallId, 600.0f, 0.0f, 0.0f, 0.0f, 0.0f, kPi * 0.5f);
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonWallWRef"), wallId, -600.0f, 0.0f, 0.0f, 0.0f, 0.0f, kPi * 0.5f);
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonPillarWRef"), pillarId, -260.0f, 120.0f, 0.0f);
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonPillarERef"), pillarId, 260.0f, 120.0f, 0.0f);
    if (!isFantasy)
        addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonReactorRef"), focalPropId, 0.0f, 400.0f, 0.0f);

    if (!isFantasy)
        addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonDroneRef"), secondNpcId, -180.0f, 180.0f, 0.0f, 0.0f, 0.0f, kPi);
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonBossRef"), bossNpcId, 0.0f, 260.0f, 0.0f, 0.0f, 0.0f, kPi);
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonWeaponPickupRef"), weap2Id, -180.0f, -120.0f, 20.0f);
    addPlacedRef(data, nextId, dungeonCell.formId, QStringLiteral("Starter_DungeonAmmoPickupRef"), ammoId, -140.0f, -120.0f, 10.0f);

    addPlacedRef(data, nextId, dungeonCell.formId,
                 QStringLiteral("Starter_DungeonToHubDoorRef"), doorBId,
                 0.0f, -560.0f, 0.0f, 0.0f, 0.0f, kPi, 1.0f,
                 makeXtelPayload(hubDoorRefId, 0.0f, 450.0f, 0.0f, 0.0f, 0.0f, kPi),
                 dungeonDoorRefId);

    result.startCellEditorId = hubCell.editorId;
    result.ok = true;
    return result;
}

GameTemplateResult GameTemplate::createInDirectory(const GameTemplateConfig& config)
{
    GameTemplateResult result;
    if (config.outputDataDir.trimmed().isEmpty())
    {
        result.error = QStringLiteral("Target output Data directory is empty.");
        return result;
    }

    if (!QDir().mkpath(config.outputDataDir))
    {
        result.error = QStringLiteral("Failed to create Data directory '%1'.").arg(config.outputDataDir);
        return result;
    }

    QString fileName = config.esmFileName.trimmed();
    if (fileName.isEmpty())
        fileName = slugifyTitle(config.gameTitle) + QStringLiteral(".esm");
    else if (!fileName.contains(QLatin1Char('.')))
        fileName += QStringLiteral(".esm");

    const QString pluginPath = QDir(config.outputDataDir).filePath(fileName);

    FilePaths paths(QStringLiteral("openck"));
    paths.dataDir.setPath(config.outputDataDir);

    Document doc({}, pluginPath, /*isNew=*/true, NewPluginOptions{}, paths);
    result = populateData(doc.getData(), config, &result.generatedMeshes);
    if (!result.ok)
        return result;

    doc.save(pluginPath);
    const QFileInfo fi(pluginPath);
    if (!fi.exists() || fi.size() <= 0)
    {
        result.ok = false;
        result.error = QStringLiteral("Failed to write starter plugin '%1'.").arg(pluginPath);
        return result;
    }

    result.pluginPath = pluginPath;
    return result;
}
