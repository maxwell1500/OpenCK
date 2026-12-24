#include "tes3to5migrator.hpp"

#include "../doc/document.hpp"
#include "../game/gameownershipguard.hpp"
#include "../world/data.hpp"
#include "../world/idcollection.hpp"
#include "../world/record.hpp"
#include "terrainedit.hpp"

#include "../../../libs/components/tier1_components.hpp"
#include "../../../libs/components/tier2_components.hpp"
#include "../../../libs/components/tier3_components.hpp"
#include "../../../libs/components/tesfullname.hpp"
#include "../../../libs/files/esm/alchrecord.hpp"
#include "../../../libs/files/esm/armorrecord.hpp"
#include "../../../libs/files/esm/bookrecord.hpp"
#include "../../../libs/files/esm/cellrecord.hpp"
#include "../../../libs/files/esm/clothrecord.hpp"
#include "../../../libs/files/esm/contrecord.hpp"
#include "../../../libs/files/esm/doorrecord.hpp"
#include "../../../libs/files/esm/esmreader.hpp"
#include "../../../libs/files/esm/ingrrecord.hpp"
#include "../../../libs/files/esm/landrecord.hpp"
#include "../../../libs/files/esm/lighrecord.hpp"
#include "../../../libs/files/esm/ltexrecord.hpp"
#include "../../../libs/files/esm/miscrecord.hpp"
#include "../../../libs/files/esm/npcrecord.hpp"
#include "../../../libs/files/esm/records.hpp"
#include "../../../libs/files/esm/refrecord.hpp"
#include "../../../libs/files/esm/statrecord.hpp"
#include "../../../libs/files/esm/tes4.hpp"
#include "../../../libs/files/esm/weaprecord.hpp"
#include "../../../libs/files/esm/worldspacerecord.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace {

constexpr int kTes3Grid = 65;
constexpr int kTes3Quads = 64;
constexpr int kTes3Verts = kTes3Grid * kTes3Grid;
constexpr int kTes5Grid = 33;
constexpr int kTes3CellSize = 8192;
constexpr int kTes5CellSize = 4096;

void putU16(QByteArray& bytes, int off, quint16 v)
{
    bytes[off] = static_cast<char>(v & 0xffu);
    bytes[off + 1] = static_cast<char>((v >> 8) & 0xffu);
}

void putU32(QByteArray& bytes, int off, quint32 v)
{
    bytes[off] = static_cast<char>(v & 0xffu);
    bytes[off + 1] = static_cast<char>((v >> 8) & 0xffu);
    bytes[off + 2] = static_cast<char>((v >> 16) & 0xffu);
    bytes[off + 3] = static_cast<char>((v >> 24) & 0xffu);
}

void putI32(QByteArray& bytes, int off, qint32 v) { putU32(bytes, off, static_cast<quint32>(v)); }

void putF32(QByteArray& bytes, int off, float v)
{
    quint32 bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    putU32(bytes, off, bits);
}

void appendU32(QByteArray& bytes, quint32 v)
{
    bytes.append(static_cast<char>(v & 0xffu));
    bytes.append(static_cast<char>((v >> 8) & 0xffu));
    bytes.append(static_cast<char>((v >> 16) & 0xffu));
    bytes.append(static_cast<char>((v >> 24) & 0xffu));
}

quint16 getU16(const QByteArray& b, int off)
{
    if (off < 0 || off + 2 > b.size())
        return 0;
    return static_cast<quint16>(static_cast<quint8>(b.at(off)) |
                                (static_cast<quint16>(static_cast<quint8>(b.at(off + 1))) << 8));
}

quint32 getU32(const QByteArray& b, int off)
{
    if (off < 0 || off + 4 > b.size())
        return 0;
    return static_cast<quint32>(static_cast<quint8>(b.at(off))) |
           (static_cast<quint32>(static_cast<quint8>(b.at(off + 1))) << 8) |
           (static_cast<quint32>(static_cast<quint8>(b.at(off + 2))) << 16) |
           (static_cast<quint32>(static_cast<quint8>(b.at(off + 3))) << 24);
}

qint32 getI32(const QByteArray& b, int off) { return static_cast<qint32>(getU32(b, off)); }

float getF32(const QByteArray& b, int off)
{
    const quint32 bits = getU32(b, off);
    float v = 0.0f;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
}

QByteArray zBytes(const QString& s)
{
    QByteArray out = s.toUtf8();
    out.append('\0');
    return out;
}

QString decodeZ(const QByteArray& bytes, int off = 0)
{
    if (off < 0 || off >= bytes.size())
        return QString();
    int end = bytes.indexOf('\0', off);
    if (end < 0)
        end = bytes.size();
    return QString::fromUtf8(bytes.constData() + off, end - off);
}

struct InputSub
{
    NAME name = 0;
    QByteArray data;
};

struct InputRecord
{
    NAME code = 0;
    QString editorId;
    QVector<InputSub> subs;
    quint32 flags = 0;
};

QString codeName(NAME code)
{
    return nameToQString(code).trimmed();
}

const QByteArray* firstSub(const InputRecord& rec, NAME name)
{
    for (const InputSub& sub : rec.subs)
        if (sub.name == name)
            return &sub.data;
    return nullptr;
}

QVector<const QByteArray*> allSubs(const InputRecord& rec, NAME name)
{
    QVector<const QByteArray*> out;
    for (const InputSub& sub : rec.subs)
        if (sub.name == name)
            out.append(&sub.data);
    return out;
}

QString subString(const InputRecord& rec, NAME name)
{
    const QByteArray* data = firstSub(rec, name);
    return data ? decodeZ(*data) : QString();
}

class FormIdAllocator
{
public:
    explicit FormIdAllocator(quint32 start = 0x00000800u) : mNext(start) {}

    quint32 allocate(const QString& key)
    {
        const QString k = key.trimmed().toLower();
        auto it = mIds.constFind(k);
        if (it != mIds.constEnd())
            return it.value();
        const quint32 id = mNext++;
        mIds.insert(k, id);
        return id;
    }

    bool contains(const QString& key) const
    {
        return mIds.contains(key.trimmed().toLower());
    }

private:
    quint32 mNext = 0x00000800u;
    QHash<QString, quint32> mIds;
};

bool readTes3Records(const QString& inputPath, QVector<InputRecord>& records,
                     QStringList& warnings, QString* error)
{
    const QFileInfo fi(inputPath);
    if (!fi.exists() || !fi.isFile()) {
        *error = QStringLiteral("Input plugin '%1' does not exist").arg(inputPath);
        return false;
    }
    if (GameOwnershipGuard::isReservedRetailMasterName(fi.fileName())) {
        *error = QStringLiteral("Refusing reserved retail master input '%1'").arg(fi.fileName());
        return false;
    }

    ESMReader reader(inputPath);
    try {
        reader.open();
    } catch (const std::exception& e) {
        *error = QStringLiteral("Failed to open '%1': %2").arg(fi.fileName(), QString::fromUtf8(e.what()));
        return false;
    }
    if (!reader.tes3()) {
        *error = QStringLiteral("Input plugin '%1' is not a TES3/Morrowind plugin").arg(fi.fileName());
        return false;
    }

    const Header& header = reader.getHeader();
    for (const MasterData& master : header.masters) {
        if (GameOwnershipGuard::isReservedRetailMasterName(master.name)) {
            *error = QStringLiteral("Refusing input plugin '%1' that depends on reserved retail master '%2'")
                         .arg(fi.fileName(), master.name);
            return false;
        }
        warnings.append(QStringLiteral("Master dependency '%1' was not loaded or migrated; only records contained in the input plugin are converted")
                            .arg(master.name));
    }

    while (reader.isLeft()) {
        const NAME code = reader.readName();
        if (code == 0)
            break;
        const RecHeader recHeader = reader.readHeader();
        InputRecord rec;
        rec.code = code;
        rec.flags = recHeader.flags.val;
        bool sawName = false;
        while (reader.isRecLeft()) {
            const NAME subName = reader.readNSubHeader();
            if (subName == 0)
                break;
            InputSub sub;
            sub.name = subName;
            reader.readRawSubData(sub.data);
            if (!sawName && subName == NAME('NAME')) {
                rec.editorId = decodeZ(sub.data);
                sawName = true;
            }
            rec.subs.append(std::move(sub));
        }
        records.append(std::move(rec));
    }
    if (records.isEmpty()) {
        *error = QStringLiteral("TES3 plugin '%1' contains no records").arg(fi.fileName());
        return false;
    }
    return true;
}

const QSet<NAME>& supportedBaseCodes()
{
    static const QSet<NAME> codes = {
        NAME('STAT'), NAME('DOOR'), NAME('CONT'), NAME('WEAP'), NAME('ARMO'),
        NAME('CLOT'), NAME('ALCH'), NAME('INGR'), NAME('MISC'), NAME('BOOK'),
        NAME('LIGH'), NAME('CREA'), NAME('NPC_'), NAME('LTEX'),
    };
    return codes;
}

struct SourceRef
{
    quint32 refNum = 0;
    QString baseId;
    float posX = 0.0f, posY = 0.0f, posZ = 0.0f;
    float rotX = 0.0f, rotY = 0.0f, rotZ = 0.0f;
    float scale = 1.0f;
    bool hasTransform = false;
    bool hasDodt = false;
    float dodtPosX = 0.0f, dodtPosY = 0.0f, dodtPosZ = 0.0f;
    float dodtRotX = 0.0f, dodtRotY = 0.0f, dodtRotZ = 0.0f;
    QString destCell;
    QString ownerEditorId;
    QVector<QString> unmappedSubs;
};

struct SourceCell
{
    const InputRecord* record = nullptr;
    QString editorId;
    bool interior = false;
    quint32 tes3Flags = 0;
    int gridX = 0;
    int gridY = 0;
    bool hasWater = false;
    float waterHeight = 0.0f;
    QVector<SourceRef> refs;
    QVector<QString> unmappedSubs;

    struct OutCell
    {
        int gridX = 0;
        int gridY = 0;
        QString editorId;
        quint32 cellFormId = 0;
        quint32 landFormId = 0;
    };
    QVector<OutCell> outCells;
};

struct SourceLand
{
    const InputRecord* record = nullptr;
    int gridX = 0;
    int gridY = 0;
    bool hasHeights = false;
    bool hasNormals = false;
    bool hasColors = false;
    bool hasTextures = false;
    QVector<float> heights; // 65x65
    QByteArray normals;     // 65x65x3
    QByteArray colors;      // 65x65x3
    QVector<quint16> textures; // 16x16
    QVector<QString> unmappedSubs;
};

quint64 gridKey(int gx, int gy)
{
    return (static_cast<quint64>(static_cast<quint32>(gx)) << 32) |
           static_cast<quint32>(gy);
}

void noteUnmapped(const InputRecord& rec, const QSet<NAME>& consumed, const QString& context,
                  MigrationReport& report)
{
    QSet<NAME> counted;
    for (const InputSub& sub : rec.subs) {
        if (consumed.contains(sub.name) || counted.contains(sub.name))
            continue;
        counted.insert(sub.name);
        int count = 0;
        for (const InputSub& other : rec.subs)
            if (other.name == sub.name)
                ++count;
        report.warnings.append(QStringLiteral("%1 '%2': unmapped TES3 subrecord %3 (%4 occurrence(s)) was not migrated")
                                   .arg(context, rec.editorId, codeName(sub.name))
                                   .arg(count));
        report.skipped += count;
    }
}

void noteSkipped(MigrationReport& report, const InputRecord& rec, const QString& context,
                 const QString& detail, int count = 1)
{
    report.warnings.append(QStringLiteral("%1 '%2': %3").arg(context, rec.editorId, detail));
    report.skipped += count;
}

bool parseSourceCell(const InputRecord& rec, SourceCell& out, MigrationReport& report)
{
    out.record = &rec;
    out.editorId = rec.editorId.trimmed();
    if (out.editorId.isEmpty()) {
        report.warnings.append(QStringLiteral("CELL record has no NAME editor id; skipped"));
        ++report.skipped;
        return false;
    }
    bool inRef = false;
    SourceRef cur;
    auto flushRef = [&]() {
        if (inRef) {
            out.refs.append(cur);
            cur = SourceRef{};
            inRef = false;
        }
    };

    for (const InputSub& sub : rec.subs) {
        if (sub.name == NAME('FRMR')) {
            flushRef();
            inRef = true;
            cur = SourceRef{};
            cur.refNum = sub.data.size() >= 4 ? getU32(sub.data, 0) : 0;
            continue;
        }
        if (!inRef) {
            if (sub.name == NAME('NAME')) {
                // editorId already decoded
            } else if (sub.name == NAME('DATA') && sub.data.size() >= 12) {
                out.tes3Flags = getU32(sub.data, 0);
                out.interior = (out.tes3Flags & 0x1u) != 0;
                out.gridX = getI32(sub.data, 4);
                out.gridY = getI32(sub.data, 8);
            } else if (sub.name == NAME('WHGT') && sub.data.size() >= 4) {
                const float value = getF32(sub.data, 0);
                if (std::isfinite(value)) {
                    out.hasWater = true;
                    out.waterHeight = value;
                }
            } else if (sub.name == NAME('FNAM') || sub.name == NAME('NAM5') ||
                       sub.name == NAME('AMBI') || sub.name == NAME('RGNN') ||
                       sub.name == NAME('NAM0') || sub.name == NAME('NAM9')) {
                // Known TES3 cell presentation data with no direct M31 target.
                out.unmappedSubs.append(codeName(sub.name));
            } else {
                out.unmappedSubs.append(codeName(sub.name));
            }
        } else {
            if (sub.name == NAME('NAME')) {
                if (cur.baseId.isEmpty())
                    cur.baseId = decodeZ(sub.data);
            } else if (sub.name == NAME('XSCL') && sub.data.size() >= 4) {
                const float s = getF32(sub.data, 0);
                if (std::isfinite(s))
                    cur.scale = s;
            } else if (sub.name == NAME('DATA') && sub.data.size() == 24 && !cur.hasTransform) {
                cur.posX = getF32(sub.data, 0);
                cur.posY = getF32(sub.data, 4);
                cur.posZ = getF32(sub.data, 8);
                cur.rotX = getF32(sub.data, 12);
                cur.rotY = getF32(sub.data, 16);
                cur.rotZ = getF32(sub.data, 20);
                cur.hasTransform = true;
            } else if (sub.name == NAME('DODT') && sub.data.size() >= 24) {
                cur.hasDodt = true;
                cur.dodtPosX = getF32(sub.data, 0);
                cur.dodtPosY = getF32(sub.data, 4);
                cur.dodtPosZ = getF32(sub.data, 8);
                cur.dodtRotX = getF32(sub.data, 12);
                cur.dodtRotY = getF32(sub.data, 16);
                cur.dodtRotZ = getF32(sub.data, 20);
            } else if (sub.name == NAME('DNAM')) {
                cur.destCell = decodeZ(sub.data);
            } else if (sub.name == NAME('ANAM')) {
                cur.ownerEditorId = decodeZ(sub.data);
            } else if (sub.name == NAME('FLTV') || sub.name == NAME('KNAM') ||
                       sub.name == NAME('TNAM') || sub.name == NAME('XOWN')) {
                cur.unmappedSubs.append(codeName(sub.name));
            } else {
                cur.unmappedSubs.append(codeName(sub.name));
            }
        }
    }
    flushRef();
    return true;
}

bool parseSourceLand(const InputRecord& rec, SourceLand& out)
{
    const QByteArray* intv = firstSub(rec, NAME('INTV'));
    if (!intv || intv->size() < 8)
        return false;
    out.record = &rec;
    out.gridX = getI32(*intv, 0);
    out.gridY = getI32(*intv, 4);
    for (const InputSub& s : rec.subs) {
        if (s.name != NAME('INTV') && s.name != NAME('VHGT') && s.name != NAME('VNML') &&
            s.name != NAME('VCLR') && s.name != NAME('VTEX')) {
            const QString tag = codeName(s.name);
            if (!out.unmappedSubs.contains(tag))
                out.unmappedSubs.append(tag);
        }
    }

    if (const QByteArray* vhgt = firstSub(rec, NAME('VHGT'))) {
        if (vhgt->size() >= 4 + kTes3Verts) {
            const float offset = getF32(*vhgt, 0);
            if (std::isfinite(offset)) {
                out.heights.resize(kTes3Verts);
                float rowUnits = offset;
                for (int y = 0; y < kTes3Grid; ++y) {
                    rowUnits += static_cast<float>(static_cast<qint8>(vhgt->at(4 + y * kTes3Grid)));
                    float colUnits = rowUnits;
                    out.heights[y * kTes3Grid] = colUnits * 8.0f;
                    for (int x = 1; x < kTes3Grid; ++x) {
                        colUnits += static_cast<float>(static_cast<qint8>(vhgt->at(4 + y * kTes3Grid + x)));
                        out.heights[y * kTes3Grid + x] = colUnits * 8.0f;
                    }
                }
                out.hasHeights = true;
            }
        }
    }
    if (const QByteArray* vnml = firstSub(rec, NAME('VNML'))) {
        if (vnml->size() >= kTes3Verts * 3) {
            out.normals = vnml->left(kTes3Verts * 3);
            out.hasNormals = true;
        }
    }
    if (const QByteArray* vclr = firstSub(rec, NAME('VCLR'))) {
        if (vclr->size() >= kTes3Verts * 3) {
            out.colors = vclr->left(kTes3Verts * 3);
            out.hasColors = true;
        }
    }
    if (const QByteArray* vtex = firstSub(rec, NAME('VTEX'))) {
        if (vtex->size() >= 16 * 16 * 2) {
            out.textures.resize(16 * 16);
            for (int i = 0; i < 16 * 16; ++i)
                out.textures[i] = getU16(*vtex, i * 2);
            out.hasTextures = true;
        }
    }
    return true;
}

void ensureNpcComponents(NpcRecord& record, quint32 mappedFlags, int level, int health,
                         int magicka, int stamina)
{
    record.flags = mappedFlags;
    record.level = static_cast<quint32>(std::max(0, level));
    record.health = static_cast<quint32>(std::max(0, health));
    record.magicka = static_cast<quint32>(std::max(0, magicka));
    record.stamina = static_cast<quint32>(std::max(0, stamina));
    record.acbs.flags = mappedFlags;
    record.acbs.level = static_cast<qint16>(std::max(0, std::min(level, 32767)));
    record.acbs.calcMin = 0;
    record.acbs.calcMax = 0;
    record.acbs.speedMult = 100;
    auto* actor = static_cast<tescomponents::TESActorBaseData_Component*>(
        record.components.findByName(QStringLiteral("TESActorBaseData")));
    if (actor) {
        actor->flags = mappedFlags;
        actor->baseSpell = 0;
        actor->fatigue = 0;
        actor->barterGold = 0;
        actor->level = static_cast<qint16>(std::max(0, std::min(level, 32767)));
        actor->calcMin = 0;
        actor->calcMax = 0;
        actor->speedMult = 100;
        actor->extendedAcbs = true;
    }
}

void appendRaw(QVector<RawSubRecord>& raws, NAME name, const QByteArray& data)
{
    RawSubRecord raw;
    raw.name = name;
    raw.data = data;
    raws.append(raw);
}

void appendRawZ(QVector<RawSubRecord>& raws, NAME name, const QString& value)
{
    if (!value.isEmpty())
        appendRaw(raws, name, zBytes(value));
}

struct PendingRef
{
    quint32 formId = 0;
    quint32 baseFormId = 0;
    bool baseIsDoor = false;
    const SourceCell* sourceCell = nullptr;
    SourceRef source;
    quint32 cellFormId = 0;
    quint32 ownerFormId = 0;
    QVector<RawSubRecord> raws;
    bool hasXtel = false;
};

} // namespace

QJsonObject MigrationReport::toJson() const
{
    QJsonObject obj;
    obj.insert(QStringLiteral("ok"), ok);
    if (!error.isEmpty())
        obj.insert(QStringLiteral("error"), error);
    obj.insert(QStringLiteral("objectsConverted"), objectsConverted);
    obj.insert(QStringLiteral("cellsConverted"), cellsConverted);
    obj.insert(QStringLiteral("exteriorCellsSplit"), exteriorCellsSplit);
    obj.insert(QStringLiteral("landCellsWritten"), landCellsWritten);
    obj.insert(QStringLiteral("refsConverted"), refsConverted);
    obj.insert(QStringLiteral("doorsLinked"), doorsLinked);
    obj.insert(QStringLiteral("npcsConverted"), npcsConverted);
    obj.insert(QStringLiteral("approximated"), approximated);
    obj.insert(QStringLiteral("skipped"), skipped);

    QJsonObject ids;
    for (auto it = idMap.constBegin(); it != idMap.constEnd(); ++it) {
        ids.insert(it.key(), QStringLiteral("0x%1").arg(it.value(), 8, 16, QLatin1Char('0')));
    }
    obj.insert(QStringLiteral("idMap"), ids);

    QJsonArray warns;
    for (const QString& warning : warnings)
        warns.append(warning);
    obj.insert(QStringLiteral("warnings"), warns);

    QJsonArray todoArray;
    for (const QString& todo : todos)
        todoArray.append(todo);
    obj.insert(QStringLiteral("todos"), todoArray);
    return obj;
}

QByteArray MigrationReport::toJsonBytes() const
{
    return QJsonDocument(toJson()).toJson(QJsonDocument::Indented);
}

bool MigrationReport::writeJson(const QString& path, QString* error) const
{
    const QFileInfo fi(path);
    if (!fi.absolutePath().isEmpty())
        QDir().mkpath(fi.absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error)
            *error = QStringLiteral("Cannot open migration report '%1' for writing").arg(path);
        return false;
    }
    QByteArray payload = toJsonBytes();
    payload.append('\n');
    if (file.write(payload) != payload.size() || !file.commit()) {
        if (error)
            *error = QStringLiteral("Failed to write migration report '%1': %2").arg(path, file.errorString());
        return false;
    }
    return true;
}

bool migrateTes3ToTes5(const QString& inputPath, const QString& outputPath,
                       const QString& reportPath, const Tes3To5Options& options,
                       MigrationReport* report)
{
    MigrationReport local;
    local.todos = {
        QStringLiteral("Convert TES3 SCRI scripts to TES5 scripts/VMAD"),
        QStringLiteral("Convert TES3 SPEL/ENCH/MGEF effect graphs for ALCH/INGR/BOOK/WEAP/ARMO"),
        QStringLiteral("Replace VTEX->BTXT quadrant base-texture approximation with layered ATXT/VTXT splat maps"),
        QStringLiteral("Convert TES3 RACE/CLAS/FACT records to provide NPC_ RNAM/CNAM/ANAM links"),
    };

    auto finish = [&](bool ok, const QString& error) {
        local.ok = ok;
        local.error = error;
        if (!reportPath.isEmpty()) {
            QString reportError;
            if (!local.writeJson(reportPath, &reportError) && ok)
                local.error = reportError;
        }
        if (report)
            *report = local;
        return ok;
    };

    const QFileInfo inInfo(inputPath);
    const QFileInfo outInfo(outputPath);
    if (outputPath.trimmed().isEmpty())
        return finish(false, QStringLiteral("Output path is required"));
    if (inInfo.absoluteFilePath().compare(outInfo.absoluteFilePath(), Qt::CaseInsensitive) == 0)
        return finish(false, QStringLiteral("Output path must differ from the input plugin path"));

    QVector<InputRecord> records;
    QString readError;
    if (!readTes3Records(inputPath, records, local.warnings, &readError))
        return finish(false, readError);

    QVector<SourceCell> cells;
    QHash<QString, int> cellByEditorId;
    QHash<quint64, SourceLand> lands;
    QSet<const InputRecord*> consumedRecords;

    QSet<quint64> landKeys;
    for (const InputRecord& rec : records) {
        if (rec.code == NAME('CELL')) {
            SourceCell cell;
            if (parseSourceCell(rec, cell, local)) {
                if (cellByEditorId.contains(cell.editorId.toLower())) {
                    local.warnings.append(QStringLiteral("Duplicate TES3 CELL '%1' skipped").arg(cell.editorId));
                    ++local.skipped;
                } else {
                    cellByEditorId.insert(cell.editorId.toLower(), cells.size());
                    for (const QString& tag : cell.unmappedSubs) {
                        local.warnings.append(QStringLiteral("CELL '%1': presentation subrecord %2 was not migrated")
                                                  .arg(cell.editorId, tag));
                        ++local.skipped;
                    }
                    for (const SourceRef& ref : cell.refs) {
                        for (const QString& tag : ref.unmappedSubs) {
                            local.warnings.append(QStringLiteral("CELL '%1' ref %2: subrecord %3 was not migrated")
                                                      .arg(cell.editorId, QString::number(ref.refNum), tag));
                            ++local.skipped;
                        }
                    }
                    cells.append(cell);
                }
                consumedRecords.insert(&rec);
            }
        } else if (rec.code == NAME('LAND')) {
            SourceLand land;
            if (!parseSourceLand(rec, land)) {
                local.warnings.append(QStringLiteral("TES3 LAND record without valid INTV coordinates skipped"));
                ++local.skipped;
            } else {
                const quint64 key = gridKey(land.gridX, land.gridY);
                if (lands.contains(key)) {
                    local.warnings.append(QStringLiteral("Duplicate TES3 LAND at (%1,%2) skipped").arg(land.gridX).arg(land.gridY));
                    ++local.skipped;
                } else {
                    lands.insert(key, land);
                    for (const QString& tag : land.unmappedSubs) {
                        local.warnings.append(QStringLiteral("LAND (%1,%2): unmapped subrecord %3 was not migrated")
                                                  .arg(land.gridX).arg(land.gridY).arg(tag));
                        ++local.skipped;
                    }
                }
            }
            consumedRecords.insert(&rec);
        }
    }

    if (cells.isEmpty())
        return finish(false, QStringLiteral("TES3 plugin contains no CELL records"));

    // Unsupported TES3 record types: one warning per type, counted per record.
    QMap<QString, int> unsupportedCounts;
    QSet<NAME> seenUnsupported;
    for (const InputRecord& rec : records) {
        if (consumedRecords.contains(&rec) || rec.code == NAME('CELL') || rec.code == NAME('LAND'))
            continue;
        if (supportedBaseCodes().contains(rec.code))
            continue;
        if (!seenUnsupported.contains(rec.code)) {
            seenUnsupported.insert(rec.code);
            unsupportedCounts.insert(codeName(rec.code), 0);
        }
        unsupportedCounts[codeName(rec.code)] += 1;
    }
    for (auto it = unsupportedCounts.constBegin(); it != unsupportedCounts.constEnd(); ++it) {
        local.warnings.append(QStringLiteral("Skipped %1 unsupported TES3 %2 record(s) (no M31 TES5 mapping)")
                                  .arg(it.value()).arg(it.key()));
        local.skipped += it.value();
    }

    const bool hasExterior = std::any_of(cells.cbegin(), cells.cend(),
                                         [](const SourceCell& c) { return !c.interior; });
    QString worldId = options.worldspaceEditorId.trimmed();
    if (hasExterior && worldId.isEmpty()) {
        for (const SourceCell& cell : cells) {
            if (cell.interior)
                continue;
            const int at = cell.editorId.indexOf(QStringLiteral("_Cell_"), 0, Qt::CaseInsensitive);
            if (at > 0) {
                worldId = cell.editorId.left(at);
                break;
            }
        }
        if (worldId.isEmpty())
            worldId = QStringLiteral("MigratedWorld");
    }
    const QString worldName = options.worldspaceName.trimmed().isEmpty()
        ? worldId : options.worldspaceName.trimmed();

    float waterHeight = options.waterHeight;
    bool sawWater = false;
    for (const SourceCell& cell : cells) {
        if (cell.interior || !cell.hasWater)
            continue;
        if (!sawWater) {
            waterHeight = cell.waterHeight;
            sawWater = true;
        } else if (std::fabs(cell.waterHeight - waterHeight) > 0.01f) {
            local.warnings.append(QStringLiteral("Exterior cell WHGT differs from the first WRLD water height (using %1)")
                                      .arg(waterHeight));
        }
    }

    FormIdAllocator allocator;
    QHash<QString, quint32> objectFormId;
    QSet<QString> doorBaseKeys;
    QHash<int, quint32> ltexIndexToFormId;
    QVector<const InputRecord*> baseOrder;
    QSet<QString> usedEditorIds;

    auto recordId = [&](const QString& key, quint32 id) { local.idMap.insert(key.trimmed().toLower(), id); };

    for (const InputRecord& rec : records) {
        if (!supportedBaseCodes().contains(rec.code))
            continue;
        const QString id = rec.editorId.trimmed();
        if (id.isEmpty()) {
            local.warnings.append(QStringLiteral("%1 record has no NAME editor id; skipped").arg(codeName(rec.code)));
            ++local.skipped;
            continue;
        }
        const QString key = id.toLower();
        if (usedEditorIds.contains(key)) {
            local.warnings.append(QStringLiteral("Duplicate %1 editor id '%2' skipped").arg(codeName(rec.code), id));
            ++local.skipped;
            continue;
        }
        usedEditorIds.insert(key);
        const quint32 fid = allocator.allocate(key);
        objectFormId.insert(key, fid);
        recordId(key, fid);
        if (rec.code == NAME('DOOR'))
            doorBaseKeys.insert(key);
        baseOrder.append(&rec);
    }

    if (objectFormId.isEmpty()) {
        local.warnings.append(QStringLiteral("Input plugin contains no supported base objects; continuing with cells only"));
    }

    // Worldspace allocation.
    quint32 worldFormId = 0;
    if (hasExterior) {
        QString worldKey = worldId.toLower();
        if (usedEditorIds.contains(worldKey)) {
            local.warnings.append(QStringLiteral("Derived WRLD editor id '%1' collides with a base object; using '%1_World'")
                                      .arg(worldId));
            worldId += QStringLiteral("_World");
            worldKey = worldId.toLower();
        }
        usedEditorIds.insert(worldKey);
        worldFormId = allocator.allocate(worldKey);
        recordId(worldKey, worldFormId);
    }

    int worldMinX = std::numeric_limits<int>::max();
    int worldMinY = std::numeric_limits<int>::max();
    int worldMaxX = std::numeric_limits<int>::min();
    int worldMaxY = std::numeric_limits<int>::min();

    // Allocate split exterior cells, interior cells, and LANDs in source order.
    for (SourceCell& cell : cells) {
        cell.outCells.clear();
        if (cell.interior) {
            QString key = cell.editorId.toLower();
            if (usedEditorIds.contains(key)) {
                local.warnings.append(QStringLiteral("Interior CELL id '%1' collides with an existing id; skipped").arg(cell.editorId));
                ++local.skipped;
                continue;
            }
            usedEditorIds.insert(key);
            SourceCell::OutCell out;
            out.gridX = 0;
            out.gridY = 0;
            out.editorId = cell.editorId;
            out.cellFormId = allocator.allocate(key);
            recordId(key, out.cellFormId);
            cell.outCells.append(out);
            continue;
        }

        // For the first exterior source cell, emit the north-east split first
        // so a 2x2 source grid starts at output (1,1) with a full 3x3 terrain
        // neighbourhood for the engine's direct-plugin headless start cell.
        static const int quadOrderFirst[4][2] = {{1, 1}, {0, 1}, {1, 0}, {0, 0}};
        static const int quadOrderRest[4][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
        const bool firstExterior = worldMinX == std::numeric_limits<int>::max();
        const auto& order = firstExterior ? quadOrderFirst : quadOrderRest;
        for (int qi = 0; qi < 4; ++qi) {
            const int qx = order[qi][0];
            const int qy = order[qi][1];
            const int tgx = 2 * cell.gridX + qx;
            const int tgy = 2 * cell.gridY + qy;
            SourceCell::OutCell out;
            out.gridX = tgx;
            out.gridY = tgy;
            out.editorId = QStringLiteral("%1_Cell_%2_%3").arg(worldId).arg(tgx).arg(tgy);
            const QString key = out.editorId.toLower();
            if (usedEditorIds.contains(key)) {
                local.warnings.append(QStringLiteral("Split CELL editor id '%1' collides with an existing id; skipped").arg(out.editorId));
                ++local.skipped;
                continue;
            }
            usedEditorIds.insert(key);
            out.cellFormId = allocator.allocate(key);
            recordId(key, out.cellFormId);

            const SourceLand* land = nullptr;
            const auto landIt = lands.constFind(gridKey(cell.gridX, cell.gridY));
            if (landIt != lands.constEnd()) {
                land = &landIt.value();
                const QString landId = QStringLiteral("LAND_") + out.editorId;
                out.landFormId = allocator.allocate(landId.toLower());
                recordId(landId.toLower(), out.landFormId);
                cell.outCells.append(out);
            } else {
                local.warnings.append(QStringLiteral("Split CELL '%1': source LAND (%2,%3) is missing; no LAND written")
                                          .arg(out.editorId).arg(cell.gridX).arg(cell.gridY));
                ++local.skipped;
                cell.outCells.append(out);
            }
            (void)land;
            worldMinX = std::min(worldMinX, tgx);
            worldMinY = std::min(worldMinY, tgy);
            worldMaxX = std::max(worldMaxX, tgx);
            worldMaxY = std::max(worldMaxY, tgy);
        }
        if (!cell.interior)
            ++local.exteriorCellsSplit;
    }

    // Allocate deterministic REFR form ids before resolving cross-references.
    QHash<quint64, quint32> outCellByGrid;
    for (const SourceCell& cell : cells) {
        for (const SourceCell::OutCell& oc : cell.outCells) {
            if (!cell.interior)
                outCellByGrid.insert(gridKey(oc.gridX, oc.gridY), oc.cellFormId);
        }
    }

    QVector<PendingRef> pendingRefs;
    QSet<QString> refKeys;
    int refOrdinal = 0;
    for (const SourceCell& cell : cells) {
        if (cell.outCells.isEmpty())
            continue;
        for (const SourceRef& src : cell.refs) {
            const QString baseId = src.baseId.trimmed();
            const QString baseKey = baseId.toLower();
            const auto baseIt = objectFormId.constFind(baseKey);
            if (baseId.isEmpty() || baseIt == objectFormId.constEnd()) {
                local.warnings.append(QStringLiteral("CELL '%1' ref %2: base object '%3' was not migrated; reference skipped")
                                          .arg(cell.editorId).arg(src.refNum).arg(baseId));
                ++local.skipped;
                continue;
            }

            quint32 cellFormId = 0;
            if (cell.interior) {
                cellFormId = cell.outCells.first().cellFormId;
            } else {
                const int tgx = static_cast<int>(std::floor(src.posX / static_cast<float>(kTes5CellSize)));
                const int tgy = static_cast<int>(std::floor(src.posY / static_cast<float>(kTes5CellSize)));
                for (const SourceCell::OutCell& oc : cell.outCells) {
                    if (oc.gridX == tgx && oc.gridY == tgy) {
                        cellFormId = oc.cellFormId;
                        break;
                    }
                }
                if (cellFormId == 0)
                    cellFormId = outCellByGrid.value(gridKey(tgx, tgy), 0);
            }
            if (cellFormId == 0) {
                local.warnings.append(QStringLiteral("CELL '%1' ref %2: no owning split cell for position (%3,%4); skipped")
                                          .arg(cell.editorId).arg(src.refNum)
                                          .arg(src.posX, 0, 'f', 2).arg(src.posY, 0, 'f', 2));
                ++local.skipped;
                continue;
            }
            if (!src.hasTransform) {
                local.warnings.append(QStringLiteral("CELL '%1' ref %2: missing 24-byte DATA transform; defaulted to origin")
                                          .arg(cell.editorId).arg(src.refNum));
                ++local.approximated;
            }

            QString key = QStringLiteral("ref:%1:%2").arg(cell.editorId.toLower()).arg(src.refNum);
            if (refKeys.contains(key))
                key += QStringLiteral("@%1").arg(refOrdinal);
            refKeys.insert(key);
            const quint32 refId = allocator.allocate(key);
            recordId(key, refId);

            PendingRef pending;
            pending.formId = refId;
            pending.baseFormId = baseIt.value();
            pending.baseIsDoor = doorBaseKeys.contains(baseKey);
            pending.sourceCell = &cell;
            pending.source = src;
            pending.cellFormId = cellFormId;

            if (!src.ownerEditorId.trimmed().isEmpty()) {
                const auto ownerIt = objectFormId.constFind(src.ownerEditorId.trimmed().toLower());
                if (ownerIt != objectFormId.constEnd())
                    pending.ownerFormId = ownerIt.value();
                else {
                    local.warnings.append(QStringLiteral("CELL '%1' ref %2: owner '%3' was not migrated; owner cleared")
                                              .arg(cell.editorId).arg(src.refNum, 0, 16).arg(src.ownerEditorId));
                    ++local.skipped;
                }
            }
            pendingRefs.append(std::move(pending));
            ++refOrdinal;
        }
    }

    // Resolve DODT/DNAM into 32-byte XTEL links.
    for (int i = 0; i < pendingRefs.size(); ++i) {
        PendingRef& ref = pendingRefs[i];
        if (!ref.source.hasDodt && ref.source.destCell.trimmed().isEmpty())
            continue;
        const SourceRef& src = ref.source;
        quint32 targetRefFormId = 0;
        if (!src.destCell.trimmed().isEmpty()) {
            const auto destIt = cellByEditorId.constFind(src.destCell.trimmed().toLower());
            if (destIt != cellByEditorId.constEnd()) {
                const SourceCell& destCell = cells.at(destIt.value());
                double bestDist2 = std::numeric_limits<double>::max();
                int bestIndex = -1;
                for (int j = 0; j < pendingRefs.size(); ++j) {
                    const PendingRef& candidate = pendingRefs[j];
                    if (!candidate.baseIsDoor || candidate.sourceCell != &destCell)
                        continue;
                    const double dx = static_cast<double>(candidate.source.posX) - src.dodtPosX;
                    const double dy = static_cast<double>(candidate.source.posY) - src.dodtPosY;
                    const double dz = static_cast<double>(candidate.source.posZ) - src.dodtPosZ;
                    const double dist2 = dx * dx + dy * dy + dz * dz;
                    if (dist2 < bestDist2) {
                        bestDist2 = dist2;
                        bestIndex = j;
                    }
                }
                if (bestIndex >= 0)
                    targetRefFormId = pendingRefs.at(bestIndex).formId;
                else {
                    local.warnings.append(QStringLiteral("Door ref in cell '%1' (%2): no door reference found in destination cell '%3'; XTEL target is 0")
                                              .arg(ref.sourceCell->editorId)
                                              .arg(src.refNum)
                                              .arg(src.destCell));
                    ++local.skipped;
                }
            } else {
                local.warnings.append(QStringLiteral("Door ref in cell '%1' (%2): DODT/DNAM destination cell '%3' was not migrated; XTEL target is 0")
                                          .arg(ref.sourceCell->editorId)
                                          .arg(src.refNum)
                                          .arg(src.destCell));
                ++local.skipped;
            }
        } else {
            local.warnings.append(QStringLiteral("Door ref in cell '%1' (%2): DODT has no DNAM destination cell; XTEL target is 0")
                                      .arg(ref.sourceCell->editorId)
                                      .arg(src.refNum));
            ++local.skipped;
        }

        QByteArray xtel(32, '\0');
        putU32(xtel, 0, targetRefFormId);
        putF32(xtel, 4, src.dodtPosX);
        putF32(xtel, 8, src.dodtPosY);
        putF32(xtel, 12, src.dodtPosZ);
        putF32(xtel, 16, src.dodtRotX);
        putF32(xtel, 20, src.dodtRotY);
        putF32(xtel, 24, src.dodtRotZ);
        putU32(xtel, 28, 0);
        appendRaw(ref.raws, NAME('XTEL'), xtel);
        ref.hasXtel = true;
        if (targetRefFormId != 0)
            ++local.doorsLinked;
    }

    // Create the output plugin document (no disk write until save()).
    FilePaths paths;
    const QString outDir = outInfo.absolutePath();
    paths.dataDir.setPath(outDir);
    paths.programDir.setPath(outDir);
    NewPluginOptions pluginOptions;
    pluginOptions.game = GameFormat::Game::Skyrim;
    pluginOptions.author = options.author;
    pluginOptions.nextObjectId = 0x00000800u;
    Document document(QStringList(), outputPath, true, pluginOptions, paths);
    document.setFileFlags(options.master ? static_cast<quint32>(FileFlag::Master) : 0u);
    Data& data = document.getData();

    // Convert base objects in input order, using pre-allocated form ids.
    for (const InputRecord* recPtr : baseOrder) {
        const InputRecord& rec = *recPtr;
        const QString id = rec.editorId.trimmed();
        const QString key = id.toLower();
        const quint32 fid = objectFormId.value(key);
        QSet<NAME> consumed;
        consumed.insert(NAME('NAME'));

        auto consumeString = [&](NAME name) {
            consumed.insert(name);
            return subString(rec, name);
        };

        if (rec.code == NAME('LTEX')) {
            LtexRecord out;
            out.blank();
            out.editorId = id;
            out.formId = fid;
            out.flags = 0;
            out.iconPath = consumeString(NAME('DATA'));
            consumed.insert(NAME('INTV'));
            const QByteArray* intv = firstSub(rec, NAME('INTV'));
            if (intv && intv->size() >= 4)
                ltexIndexToFormId.insert(static_cast<qint32>(getU32(*intv, 0)), fid);
            else
                noteSkipped(local, rec, QStringLiteral("LTEX"), QStringLiteral("missing INTV LTEX index"));
            if (!data.addLtex(out)) {
                local.warnings.append(QStringLiteral("LTEX '%1' could not be added to output collection").arg(id));
                ++local.skipped;
                continue;
            }
            ++local.objectsConverted;
            noteUnmapped(rec, consumed, QStringLiteral("LTEX"), local);
        } else if (rec.code == NAME('STAT')) {
            StatRecord out;
            out.blank();
            out.editorId = id;
            out.formId = fid;
            out.modelPath = consumeString(NAME('MODL'));
            if (const QByteArray* icon = firstSub(rec, NAME('ICON'))) {
                consumed.insert(NAME('ICON'));
                out.iconPath = decodeZ(*icon);
            }
            if (!data.addStat(out)) {
                local.warnings.append(QStringLiteral("STAT '%1' could not be added").arg(id));
                ++local.skipped;
                continue;
            }
            ++local.objectsConverted;
            noteUnmapped(rec, consumed, QStringLiteral("STAT"), local);
        } else if (rec.code == NAME('DOOR')) {
            DoorRecord out;
            out.blank();
            out.editorId = id;
            out.formId = fid;
            out.fullName = consumeString(NAME('FNAM'));
            out.modelPath = consumeString(NAME('MODL'));
            if (!consumeString(NAME('SNAM')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("DOOR"), QStringLiteral("SNAM sound name has no TES5 sound FormID mapping"));
            if (!consumeString(NAME('ANAM')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("DOOR"), QStringLiteral("ANAM close sound name has no TES5 sound FormID mapping"));
            if (!consumeString(NAME('ENAM')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("DOOR"), QStringLiteral("ENAM enchantment was not migrated"));
            if (!consumeString(NAME('SCRI')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("DOOR"), QStringLiteral("SCRI script name was not migrated"));
            out.hasEdid = true;
            out.hasFlags = false;
            out.hasSnam = false;
            out.components.add<tescomponents::TESFullName_Component>();
            out.components.add<tescomponents::TESModel_Component>();
            data.getDoorCollection().add(out);
            ++local.objectsConverted;
            noteUnmapped(rec, consumed, QStringLiteral("DOOR"), local);
        } else if (rec.code == NAME('CONT')) {
            ContRecord out;
            out.blank();
            out.editorId = id;
            out.formId = fid;
            const QString fullName = consumeString(NAME('FNAM'));
            const QString model = consumeString(NAME('MODL'));
            const QString icon = consumeString(NAME('ITEX'));
            consumed.insert(NAME('CNDT'));
            float weight = 0.0f;
            if (const QByteArray* cndt = firstSub(rec, NAME('CNDT'))) {
                if (cndt->size() >= 4 && std::isfinite(getF32(*cndt, 0)))
                    weight = getF32(*cndt, 0);
            } else {
                noteSkipped(local, rec, QStringLiteral("CONT"), QStringLiteral("missing CNDT weight"));
            }
            consumed.insert(NAME('FLAG'));
            if (const QByteArray* flag = firstSub(rec, NAME('FLAG'))) {
                const quint32 f = flag->size() >= 4 ? getU32(*flag, 0) : 0;
                if (f != 0) {
                    local.warnings.append(QStringLiteral("CONT '%1': TES3 FLAG 0x%2 approximated (container organic/respawn bits not representable)")
                                              .arg(id).arg(f, 0, 16));
                    ++local.approximated;
                }
            }
            if (!consumeString(NAME('SCRI')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("CONT"), QStringLiteral("SCRI script name was not migrated"));

            auto* container = static_cast<tescomponents::TESContainer_Component*>(
                out.components.findByName(QStringLiteral("TESContainer")));
            consumed.insert(NAME('NPCO'));
            const QVector<const QByteArray*> npcos = allSubs(rec, NAME('NPCO'));
            for (const QByteArray* npco : npcos) {
                QByteArray payload = *npco;
                qint32 count = 1;
                QString itemName;
                if (payload.size() >= 36) {
                    count = getI32(payload, 0);
                    itemName = decodeZ(payload, 4);
                } else if (payload.size() >= 32) {
                    itemName = decodeZ(payload, 0);
                } else {
                    continue;
                }
                const auto itemIt = objectFormId.constFind(itemName.trimmed().toLower());
                if (itemIt == objectFormId.constEnd()) {
                    local.warnings.append(QStringLiteral("CONT '%1': NPCO item '%2' was not migrated; entry skipped")
                                              .arg(id, itemName));
                    ++local.skipped;
                    continue;
                }
                if (container)
                    container->items.append({itemIt.value(), static_cast<qint32>(count)});
            }
            out.weight = weight;
            out.inventoryControl = container ? container->items.size() : 0;
            out.dataRaw = QByteArray(8, '\0');
            putF32(out.dataRaw, 0, weight);
            putU32(out.dataRaw, 4, 0);
            appendRawZ(out.rawSubRecords, NAME('FULL'), fullName);
            appendRawZ(out.rawSubRecords, NAME('MODL'), model);
            appendRawZ(out.rawSubRecords, NAME('ICON'), icon);
            if (!data.addCont(out)) {
                local.warnings.append(QStringLiteral("CONT '%1' could not be added").arg(id));
                ++local.skipped;
                continue;
            }
            ++local.objectsConverted;
            noteUnmapped(rec, consumed, QStringLiteral("CONT"), local);
        } else if (rec.code == NAME('WEAP')) {
            WeaponRecord out;
            out.blank();
            out.editorId = id;
            out.formId = fid;
            out.fullName = consumeString(NAME('FNAM'));
            out.modelPath = consumeString(NAME('MODL'));
            out.iconPath = consumeString(NAME('ITEX'));
            if (!consumeString(NAME('ENAM')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("WEAP"), QStringLiteral("ENAM enchantment string was not migrated"));
            if (!consumeString(NAME('SCRI')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("WEAP"), QStringLiteral("SCRI script name was not migrated"));

            consumed.insert(NAME('WPDT'));
            const QByteArray* wpdt = firstSub(rec, NAME('WPDT'));
            if (wpdt && wpdt->size() >= 32) {
                const float weight = getF32(*wpdt, 0);
                const quint32 value = getU32(*wpdt, 4);
                const quint16 type = getU16(*wpdt, 8);
                const quint16 health = getU16(*wpdt, 10);
                const float speed = getF32(*wpdt, 12);
                const float reach = getF32(*wpdt, 16);
                const quint16 enchantPts = getU16(*wpdt, 20);
                const quint8 chopMin = static_cast<quint8>(wpdt->at(22));
                const quint8 chopMax = static_cast<quint8>(wpdt->at(23));
                const quint8 slashMin = static_cast<quint8>(wpdt->at(24));
                const quint8 slashMax = static_cast<quint8>(wpdt->at(25));
                const quint8 thrustMin = static_cast<quint8>(wpdt->at(26));
                const quint8 thrustMax = static_cast<quint8>(wpdt->at(27));
                const quint32 wpdtFlags = getU32(*wpdt, 28);
                const quint16 damage = static_cast<quint16>(std::max({chopMax, slashMax, thrustMax}));
                out.weight = weight;
                out.value = value;
                out.weaponType = type;
                out.speed = speed;
                out.reach = reach;
                out.damage = static_cast<float>(damage);
                out.enchantment = enchantPts;
                out.hasData = false;
                out.hasFlags = false;
                out.flags = 0;
                out.hasEamt = true;
                out.eamtWidth = 2;
                out.enchantLimit = 0;

                QByteArray dataPayload(10, '\0');
                putU32(dataPayload, 0, value);
                putF32(dataPayload, 4, weight);
                putU16(dataPayload, 8, damage);
                QByteArray dnam(100, '\0');
                quint8 anim = 0;
                switch (type) {
                case 0: anim = 2; break;
                case 1: anim = 1; break;
                case 2: anim = 5; break;
                case 3: anim = 4; break;
                case 4: case 5: case 7: case 8: anim = 6; break;
                case 6: anim = 8; break;
                case 9: anim = 7; break;
                case 10: anim = 9; break;
                case 11: anim = 2; break;
                default: anim = 0; break;
                }
                dnam[0] = static_cast<char>(anim);
                putF32(dnam, 4, speed);
                putF32(dnam, 8, reach);
                putU16(dnam, 0x0C, static_cast<quint16>(wpdtFlags & 0xFFFFu));
                putF32(dnam, 0x60, 0.0f);
                putI32(dnam, 0x4C, -1);
                putI32(dnam, 0x58, -1);
                appendRaw(out.rawSubRecords, NAME('DATA'), dataPayload);
                appendRaw(out.rawSubRecords, NAME('DNAM'), dnam);
                local.warnings.append(QStringLiteral("WEAP '%1': WPDT approximated to TES5 DATA/DNAM (damage=max(%2,%3,%4), type=%5->anim=%6, health=%7; WPDT min damage/enchant points collapsed)")
                                          .arg(id).arg(static_cast<int>(chopMax)).arg(static_cast<int>(slashMax))
                                          .arg(static_cast<int>(thrustMax)).arg(static_cast<int>(type))
                                          .arg(static_cast<int>(anim)).arg(static_cast<int>(health)));
                ++local.approximated;
            } else {
                noteSkipped(local, rec, QStringLiteral("WEAP"), QStringLiteral("missing/short WPDT subrecord"));
            }
            if (!data.addWeapon(out)) {
                local.warnings.append(QStringLiteral("WEAP '%1' could not be added").arg(id));
                ++local.skipped;
                continue;
            }
            ++local.objectsConverted;
            noteUnmapped(rec, consumed, QStringLiteral("WEAP"), local);
        } else if (rec.code == NAME('ARMO')) {
            ArmorRecord out;
            out.blank();
            out.editorId = id;
            out.formId = fid;
            out.fullName = consumeString(NAME('FNAM'));
            const QString model = consumeString(NAME('MODL'));
            out.iconPath = consumeString(NAME('ITEX'));
            consumed.insert(NAME('AODT'));
            const QByteArray* aodt = firstSub(rec, NAME('AODT'));
            if (aodt && aodt->size() >= 24) {
                const quint32 type = getU32(*aodt, 0);
                const float weight = getF32(*aodt, 4);
                const quint32 value = getU32(*aodt, 8);
                const quint32 health = getU32(*aodt, 12);
                const quint32 armorRating = getU32(*aodt, 20);
                out.weight = weight;
                out.value = value;
                out.health = static_cast<float>(health);
                out.armorRating = armorRating;
                out.hasData = true;
                out.hasDnam = true;
                out.dnamWidth = 4;
                out.hasFlag = false;
                out.flags = 0;
                out.modelPath.clear();
                appendRawZ(out.rawSubRecords, NAME('MOD2'), model);
                if (type != 0) {
                    local.warnings.append(QStringLiteral("ARMO '%1': AODT type %2 approximated (no ARMA/BOD2 slot conversion)")
                                              .arg(id).arg(type));
                    ++local.approximated;
                }
            } else {
                noteSkipped(local, rec, QStringLiteral("ARMO"), QStringLiteral("missing/short AODT subrecord"));
            }
            consumed.insert(NAME('INDX'));
            const auto indxCount = allSubs(rec, NAME('INDX')).size();
            if (indxCount > 0) {
                local.warnings.append(QStringLiteral("ARMO '%1': %2 INDX biped slot(s) were not migrated to BOD2/ARMA").arg(id).arg(indxCount));
                local.skipped += static_cast<int>(indxCount);
            }
            if (!consumeString(NAME('BNAM')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("ARMO"), QStringLiteral("BNAM male model path was not migrated"));
            if (!consumeString(NAME('CNAM')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("ARMO"), QStringLiteral("CNAM female model path was not migrated"));
            if (!consumeString(NAME('ENAM')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("ARMO"), QStringLiteral("ENAM enchantment was not migrated"));
            if (!consumeString(NAME('SCRI')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("ARMO"), QStringLiteral("SCRI script name was not migrated"));
            if (!data.addArmor(out)) {
                local.warnings.append(QStringLiteral("ARMO '%1' could not be added").arg(id));
                ++local.skipped;
                continue;
            }
            ++local.objectsConverted;
            noteUnmapped(rec, consumed, QStringLiteral("ARMO"), local);
        } else if (rec.code == NAME('CLOT')) {
            ClotRecord out;
            out.blank();
            out.editorId = id;
            out.formId = fid;
            const QString fullName = consumeString(NAME('FNAM'));
            const QString model = consumeString(NAME('MODL'));
            const QString icon = consumeString(NAME('ITEX'));
            consumed.insert(NAME('CTDT'));
            float weight = 0.0f;
            quint32 value = 0;
            quint32 clothType = 0;
            if (const QByteArray* ctdt = firstSub(rec, NAME('CTDT'))) {
                if (ctdt->size() >= 12) {
                    clothType = getU32(*ctdt, 0);
                    weight = getF32(*ctdt, 4);
                    value = getU16(*ctdt, 8);
                }
            } else {
                noteSkipped(local, rec, QStringLiteral("CLOT"), QStringLiteral("missing CTDT subrecord"));
            }
            consumed.insert(NAME('INDX'));
            const auto indxCount = allSubs(rec, NAME('INDX')).size();
            if (indxCount > 0) {
                local.warnings.append(QStringLiteral("CLOT '%1': %2 INDX biped slot(s) were not migrated").arg(id).arg(indxCount));
                local.skipped += static_cast<int>(indxCount);
            }
            if (!consumeString(NAME('BNAM')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("CLOT"), QStringLiteral("BNAM male model path was not migrated"));
            if (!consumeString(NAME('CNAM')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("CLOT"), QStringLiteral("CNAM female model path was not migrated"));
            if (!consumeString(NAME('ENAM')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("CLOT"), QStringLiteral("ENAM enchantment was not migrated"));
            if (!consumeString(NAME('SCRI')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("CLOT"), QStringLiteral("SCRI script name was not migrated"));
            appendRawZ(out.rawSubRecords, NAME('FULL'), fullName);
            appendRawZ(out.rawSubRecords, NAME('MOD2'), model);
            appendRawZ(out.rawSubRecords, NAME('ICON'), icon);
            QByteArray dataPayload(8, '\0');
            putU32(dataPayload, 0, value);
            putF32(dataPayload, 4, weight);
            appendRaw(out.rawSubRecords, NAME('DATA'), dataPayload);
            if (clothType != 0) {
                local.warnings.append(QStringLiteral("CLOT '%1': CTDT type %2 approximated (no TES5 clothing slot mapping)").arg(id).arg(clothType));
                ++local.approximated;
            }
            data.getClotCollection().add(out);
            ++local.objectsConverted;
            noteUnmapped(rec, consumed, QStringLiteral("CLOT"), local);
        } else if (rec.code == NAME('ALCH')) {
            AlchRecord out;
            out.blank();
            out.editorId = id;
            out.formId = fid;
            out.modelPath = consumeString(NAME('MODL'));
            const QString fullName = consumeString(NAME('FNAM'));
            QString icon = consumeString(NAME('ITEX'));
            if (icon.isEmpty())
                icon = consumeString(NAME('TEXT'));
            else
                consumed.insert(NAME('TEXT'));
            out.iconPath = icon;
            consumed.insert(NAME('ALDT'));
            if (const QByteArray* aldt = firstSub(rec, NAME('ALDT'))) {
                if (aldt->size() >= 12) {
                    out.weight = getF32(*aldt, 0);
                    out.value = getU32(*aldt, 4);
                    const quint32 flags = getU32(*aldt, 8);
                    if (flags != 0) {
                        local.warnings.append(QStringLiteral("ALCH '%1': ALDT flags 0x%2 approximated (autocalc flag has no TES5 equivalent)")
                                                  .arg(id).arg(flags, 0, 16));
                        ++local.approximated;
                    }
                }
            } else {
                noteSkipped(local, rec, QStringLiteral("ALCH"), QStringLiteral("missing ALDT subrecord"));
            }
            out.dataFields = 2;
            out.hasData = true;
            out.hasFlags = false;
            out.flags = 0;
            appendRawZ(out.rawSubRecords, NAME('FULL'), fullName);
            consumed.insert(NAME('ENAM'));
            const auto effects = allSubs(rec, NAME('ENAM'));
            if (!effects.isEmpty()) {
                local.warnings.append(QStringLiteral("ALCH '%1': %2 ENAM effect record(s) were not migrated (no MGEF/SPEL conversion)")
                                          .arg(id).arg(effects.size()));
                local.skipped += static_cast<int>(effects.size());
            }
            if (!consumeString(NAME('SCRI')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("ALCH"), QStringLiteral("SCRI script name was not migrated"));
            if (!data.addAlch(out)) {
                local.warnings.append(QStringLiteral("ALCH '%1' could not be added").arg(id));
                ++local.skipped;
                continue;
            }
            ++local.objectsConverted;
            noteUnmapped(rec, consumed, QStringLiteral("ALCH"), local);
        } else if (rec.code == NAME('INGR')) {
            IngrRecord out;
            out.blank();
            out.editorId = id;
            out.formId = fid;
            const QString fullName = consumeString(NAME('FNAM'));
            const QString model = consumeString(NAME('MODL'));
            const QString icon = consumeString(NAME('ITEX'));
            consumed.insert(NAME('IRDT'));
            if (const QByteArray* irdt = firstSub(rec, NAME('IRDT'))) {
                if (irdt->size() >= 8) {
                    out.weight = getF32(*irdt, 0);
                    out.value = getU32(*irdt, 4);
                }
                if (irdt->size() >= 56) {
                    bool hasEffect = false;
                    for (int i = 0; i < 4; ++i)
                        if (getI32(*irdt, 8 + i * 4) >= 0)
                            hasEffect = true;
                    if (hasEffect) {
                        local.warnings.append(QStringLiteral("INGR '%1': IRDT effect/skill/attribute table approximated (weight/value migrated, effects skipped)")
                                                  .arg(id));
                        ++local.approximated;
                    }
                }
            } else {
                noteSkipped(local, rec, QStringLiteral("INGR"), QStringLiteral("missing IRDT subrecord"));
            }
            out.dataWidth = 8;
            out.hasData = true;
            if (!consumeString(NAME('SCRI')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("INGR"), QStringLiteral("SCRI script name was not migrated"));
            appendRawZ(out.rawSubRecords, NAME('FULL'), fullName);
            appendRawZ(out.rawSubRecords, NAME('MODL'), model);
            appendRawZ(out.rawSubRecords, NAME('ICON'), icon);
            if (!data.addIngr(out)) {
                local.warnings.append(QStringLiteral("INGR '%1' could not be added").arg(id));
                ++local.skipped;
                continue;
            }
            ++local.objectsConverted;
            noteUnmapped(rec, consumed, QStringLiteral("INGR"), local);
        } else if (rec.code == NAME('MISC')) {
            MiscRecord out;
            out.blank();
            out.editorId = id;
            out.formId = fid;
            const QString fullName = consumeString(NAME('FNAM'));
            const QString model = consumeString(NAME('MODL'));
            const QString icon = consumeString(NAME('ITEX'));
            consumed.insert(NAME('MCDT'));
            if (const QByteArray* mcdt = firstSub(rec, NAME('MCDT'))) {
                if (mcdt->size() >= 8) {
                    out.weight = getF32(*mcdt, 0);
                    out.value = getU32(*mcdt, 4);
                }
                if (mcdt->size() >= 12) {
                    const quint32 flags = getU32(*mcdt, 8);
                    if (flags & 1u) {
                        local.warnings.append(QStringLiteral("MISC '%1': MCDT key flag approximated (no KEYM conversion)").arg(id));
                        ++local.approximated;
                    }
                }
            } else {
                noteSkipped(local, rec, QStringLiteral("MISC"), QStringLiteral("missing MCDT subrecord"));
            }
            out.hasData = true;
            if (!consumeString(NAME('SCRI')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("MISC"), QStringLiteral("SCRI script name was not migrated"));
            appendRawZ(out.rawSubRecords, NAME('FULL'), fullName);
            appendRawZ(out.rawSubRecords, NAME('MODL'), model);
            appendRawZ(out.rawSubRecords, NAME('ICON'), icon);
            if (!data.addMisc(out)) {
                local.warnings.append(QStringLiteral("MISC '%1' could not be added").arg(id));
                ++local.skipped;
                continue;
            }
            ++local.objectsConverted;
            noteUnmapped(rec, consumed, QStringLiteral("MISC"), local);
        } else if (rec.code == NAME('BOOK')) {
            BookRecord out;
            out.blank();
            out.editorId = id;
            out.formId = fid;
            const QString fullName = consumeString(NAME('FNAM'));
            const QString model = consumeString(NAME('MODL'));
            const QString icon = consumeString(NAME('ITEX'));
            const QString text = consumeString(NAME('TEXT'));
            consumed.insert(NAME('BKDT'));
            if (const QByteArray* bkdt = firstSub(rec, NAME('BKDT'))) {
                if (bkdt->size() >= 8) {
                    out.dataWeight = getF32(*bkdt, 0);
                    out.dataValue = getU32(*bkdt, 4);
                }
                if (bkdt->size() >= 20) {
                    const quint32 flags = getU32(*bkdt, 8);
                    const qint32 skill = getI32(*bkdt, 12);
                    if (flags & 1u) {
                        local.warnings.append(QStringLiteral("BOOK '%1': BKDT scroll flag approximated").arg(id));
                        ++local.approximated;
                    }
                    if (skill >= 0) {
                        local.warnings.append(QStringLiteral("BOOK '%1': BKDT skill id %2 was not migrated").arg(id).arg(skill));
                        ++local.skipped;
                    }
                }
            } else {
                noteSkipped(local, rec, QStringLiteral("BOOK"), QStringLiteral("missing BKDT subrecord"));
            }
            out.hasData = true;
            if (!consumeString(NAME('ENAM')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("BOOK"), QStringLiteral("ENAM scroll enchantment was not migrated"));
            if (!consumeString(NAME('SCRI')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("BOOK"), QStringLiteral("SCRI script name was not migrated"));
            appendRawZ(out.rawSubRecords, NAME('FULL'), fullName);
            appendRawZ(out.rawSubRecords, NAME('MODL'), model);
            appendRawZ(out.rawSubRecords, NAME('ICON'), icon);
            appendRawZ(out.rawSubRecords, NAME('DESC'), text);
            if (!data.addBook(out)) {
                local.warnings.append(QStringLiteral("BOOK '%1' could not be added").arg(id));
                ++local.skipped;
                continue;
            }
            ++local.objectsConverted;
            noteUnmapped(rec, consumed, QStringLiteral("BOOK"), local);
        } else if (rec.code == NAME('LIGH')) {
            LighRecord out;
            out.blank();
            out.editorId = id;
            out.formId = fid;
            out.fullName = consumeString(NAME('FNAM'));
            out.modelPath = consumeString(NAME('MODL'));
            out.iconPath = consumeString(NAME('ITEX'));
            consumed.insert(NAME('LHDT'));
            if (const QByteArray* lhdt = firstSub(rec, NAME('LHDT'))) {
                if (lhdt->size() >= 24) {
                    out.weight = getF32(*lhdt, 0);
                    out.value = getU32(*lhdt, 4);
                    out.time = getI32(*lhdt, 8);
                    out.radius = getU32(*lhdt, 12);
                    out.color = getU32(*lhdt, 16);
                    out.lightFlags = getU32(*lhdt, 20);
                }
            } else {
                noteSkipped(local, rec, QStringLiteral("LIGH"), QStringLiteral("missing LHDT subrecord"));
            }
            out.hasData = true;
            out.dataWidth = 32;
            out.dataExtra.clear();
            out.hasFlags = false;
            out.flags = 0;
            if (!consumeString(NAME('SNAM')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("LIGH"), QStringLiteral("SNAM sound name was not migrated"));
            if (!consumeString(NAME('SCRI')).isEmpty())
                noteSkipped(local, rec, QStringLiteral("LIGH"), QStringLiteral("SCRI script name was not migrated"));
            out.components.add<tescomponents::TESFullName_Component>();
            out.components.add<tescomponents::TESModel_Component>();
            out.components.add<tescomponents::TESTexture_Component>();
            if (auto* comp = static_cast<tescomponents::TESFullName_Component*>(
                    out.components.findByName(QStringLiteral("TESFullName"))))
                comp->fullName = out.fullName;
            if (auto* comp = static_cast<tescomponents::TESModel_Component*>(
                    out.components.findByName(QStringLiteral("TESModel"))))
                comp->modelPath = out.modelPath;
            if (auto* comp = static_cast<tescomponents::TESTexture_Component*>(
                    out.components.findByName(QStringLiteral("TESTexture"))))
                comp->iconPath = out.iconPath;
            out.loadOrder = {NAME('EDID'), NAME('FULL'), NAME('MODL'), NAME('ICON'), NAME('DATA')};
            data.getLighCollection().add(out);
            ++local.objectsConverted;
            noteUnmapped(rec, consumed, QStringLiteral("LIGH"), local);
        } else if (rec.code == NAME('CREA') || rec.code == NAME('NPC_')) {
            const bool creature = rec.code == NAME('CREA');
            NpcRecord out;
            out.blank();
            out.editorId = id;
            out.formId = fid;
            out.fullName = consumeString(NAME('FNAM'));
            const QString model = consumeString(NAME('MODL'));
            consumed.insert(NAME('NPDT'));
            int level = 0;
            int health = 0;
            int magicka = 0;
            int stamina = 0;
            const QByteArray* npdt = firstSub(rec, NAME('NPDT'));
            if (creature) {
                if (npdt && npdt->size() >= 96) {
                    level = static_cast<int>(getU32(*npdt, 4));
                    health = static_cast<int>(getU32(*npdt, 40));
                    magicka = static_cast<int>(getU32(*npdt, 44));
                    stamina = static_cast<int>(getU32(*npdt, 48));
                    local.warnings.append(QStringLiteral("CREA '%1': creature stats/attack/soul derived from 96-byte NPDT approximated as NPC_ fields").arg(id));
                } else {
                    noteSkipped(local, rec, QStringLiteral("CREA"), QStringLiteral("missing/short NPDT subrecord"));
                }
            } else {
                if (npdt && npdt->size() == 52) {
                    level = getU16(*npdt, 0);
                    health = getU16(*npdt, 38);
                    magicka = getU16(*npdt, 40);
                    stamina = getU16(*npdt, 42);
                    local.warnings.append(QStringLiteral("NPC_ '%1': 52-byte NPDT attributes/skills compressed to level/health/magicka/stamina").arg(id));
                    ++local.approximated;
                } else if (npdt && npdt->size() == 12) {
                    level = getU16(*npdt, 0);
                    local.warnings.append(QStringLiteral("NPC_ '%1': 12-byte NPDT autocalc stats mapped to level only").arg(id));
                    ++local.approximated;
                } else {
                    noteSkipped(local, rec, QStringLiteral("NPC_"), QStringLiteral("missing/invalid NPDT subrecord"));
                }
            }

            quint32 srcFlags = 0;
            consumed.insert(NAME('FLAG'));
            if (const QByteArray* flag = firstSub(rec, NAME('FLAG')))
                srcFlags = flag->size() >= 4 ? getU32(*flag, 0) : 0;
            quint32 mappedFlags = 0;
            if (creature) {
                if (srcFlags & 0x2u) mappedFlags |= 0x8u;  // respawn
                if (srcFlags & 0x80u) mappedFlags |= 0x2u; // essential
            } else {
                if (srcFlags & 0x1u) mappedFlags |= 0x1u;   // female
                if (srcFlags & 0x2u) mappedFlags |= 0x2u;   // essential
                if (srcFlags & 0x4u) mappedFlags |= 0x8u;   // respawn
                if (srcFlags & 0x10u) mappedFlags |= 0x10u; // autocalc
            }
            if (srcFlags != 0) {
                local.warnings.append(QStringLiteral("%1 '%2': TES3 FLAG 0x%3 approximated to TES5 ACBS flags 0x%4")
                                          .arg(codeName(rec.code), id)
                                          .arg(srcFlags, 0, 16).arg(mappedFlags, 0, 16));
            }
            consumeString(NAME('XSCL')); // creature base scale has no NPC_ base equivalent
            if (creature && firstSub(rec, NAME('XSCL'))) {
                local.warnings.append(QStringLiteral("CREA '%1': base XSCL scale was not migrated to NPC_").arg(id));
                ++local.skipped;
            }
            ensureNpcComponents(out, mappedFlags, level, health, magicka, stamina);

            consumed.insert(NAME('NPCO'));
            const QVector<const QByteArray*> npcos = allSubs(rec, NAME('NPCO'));
            int mappedItems = 0;
            for (const QByteArray* npco : npcos) {
                const QByteArray payload = *npco;
                qint32 count = 1;
                QString itemName;
                if (payload.size() >= 36) {
                    count = getI32(payload, 0);
                    itemName = decodeZ(payload, 4);
                } else if (payload.size() >= 32) {
                    itemName = decodeZ(payload, 0);
                } else {
                    continue;
                }
                const auto itemIt = objectFormId.constFind(itemName.trimmed().toLower());
                if (itemIt == objectFormId.constEnd()) {
                    local.warnings.append(QStringLiteral("%1 '%2': NPCO item '%3' was not migrated; entry skipped")
                                              .arg(codeName(rec.code), id, itemName));
                    ++local.skipped;
                    continue;
                }
                QByteArray cnto(8, '\0');
                putU32(cnto, 0, itemIt.value());
                putI32(cnto, 4, count);
                appendRaw(out.rawSubRecords, NAME('CNTO'), cnto);
                out.inventoryItems.append(itemIt.value());
                ++mappedItems;
            }

            consumed.insert(NAME('NPCS'));
            const auto npcs = allSubs(rec, NAME('NPCS'));
            if (!npcs.isEmpty()) {
                local.warnings.append(QStringLiteral("%1 '%2': %3 NPCS spell name(s) were not migrated (no SPEL conversion)")
                                          .arg(codeName(rec.code), id).arg(npcs.size()));
                local.skipped += static_cast<int>(npcs.size());
            }
            consumed.insert(NAME('AIDT'));
            if (!allSubs(rec, NAME('AIDT')).isEmpty()) {
                local.warnings.append(QStringLiteral("%1 '%2': AIDT AI data was not migrated").arg(codeName(rec.code), id));
                ++local.skipped;
            }
            consumed.insert(NAME('DODT'));
            consumed.insert(NAME('DNAM'));
            if (!firstSub(rec, NAME('DODT')) && !firstSub(rec, NAME('DNAM'))) {
                // no travel destination on this base actor
            } else {
                local.warnings.append(QStringLiteral("%1 '%2': actor base DODT/DNAM transport destination was not migrated").arg(codeName(rec.code), id));
                ++local.skipped;
            }
            if (!consumeString(NAME('SCRI')).isEmpty())
                noteSkipped(local, rec, codeName(rec.code), QStringLiteral("SCRI script name was not migrated"));
            if (!creature) {
                if (!consumeString(NAME('RNAM')).isEmpty())
                    noteSkipped(local, rec, QStringLiteral("NPC_"), QStringLiteral("RNAM race name has no TES5 RACE FormID link"));
                if (!consumeString(NAME('CNAM')).isEmpty())
                    noteSkipped(local, rec, QStringLiteral("NPC_"), QStringLiteral("CNAM class name has no TES5 CLAS FormID link"));
                if (!consumeString(NAME('ANAM')).isEmpty())
                    noteSkipped(local, rec, QStringLiteral("NPC_"), QStringLiteral("ANAM faction name has no TES5 FACT FormID link"));
                if (!consumeString(NAME('BNAM')).isEmpty())
                    noteSkipped(local, rec, QStringLiteral("NPC_"), QStringLiteral("BNAM head model name was not migrated"));
                if (!consumeString(NAME('KNAM')).isEmpty())
                    noteSkipped(local, rec, QStringLiteral("NPC_"), QStringLiteral("KNAM hair model name was not migrated"));
            } else {
                if (!consumeString(NAME('CNAM')).isEmpty())
                    noteSkipped(local, rec, QStringLiteral("CREA"), QStringLiteral("CNAM sound generator name was not migrated"));
                if (!consumeString(NAME('ENAM')).isEmpty())
                    noteSkipped(local, rec, QStringLiteral("CREA"), QStringLiteral("ENAM was not migrated"));
            }
            appendRawZ(out.rawSubRecords, NAME('MODL'), model);
            if (creature) {
                local.warnings.append(QStringLiteral("CREA '%1': approximated as TES5 NPC_ (%2 mapped inventory item(s))")
                                          .arg(id).arg(mappedItems));
                ++local.approximated;
            }
            if (!data.addNpc(out)) {
                local.warnings.append(QStringLiteral("%1 '%2' could not be added").arg(codeName(rec.code), id));
                ++local.skipped;
                continue;
            }
            ++local.objectsConverted;
            ++local.npcsConverted;
            noteUnmapped(rec, consumed, codeName(rec.code), local);
        }
    }

    // Worldspace record (owns split exterior cells + water height).
    if (hasExterior && worldFormId != 0) {
        WorldspaceRecord ws;
        ws.blank();
        ws.initComponents();
        ws.editorId = worldId;
        ws.name = worldName;
        ws.formId = worldFormId;
        ws.flags = 0;
        if (worldMinX > worldMaxX) {
            worldMinX = worldMinY = worldMaxX = worldMaxY = 0;
        }
        ws.mapWidth = static_cast<quint32>(worldMaxX - worldMinX + 1);
        ws.mapHeight = static_cast<quint32>(worldMaxY - worldMinY + 1);
        ws.mapNwX = worldMinX;
        ws.mapNwY = worldMinY;
        ws.mapSeX = worldMaxX;
        ws.mapSeY = worldMaxY;
        ws.dataMinX = worldMinX;
        ws.dataMinY = worldMinY;
        ws.mapSize = ws.mapWidth;
        ws.mapLodBias = 1.0f;
        ws.setMapScale(1.0f);
        ws.dataFlags = QByteArray(1, '\0');
        QByteArray dnam(8, '\0');
        putF32(dnam, 0, 0.0f);
        putF32(dnam, 4, waterHeight);
        ws.dnamData = dnam;
        ws.mOrder = {NAME('EDID'), NAME('FULL'), NAME('MNAM'), NAME('NAM2'), NAME('NAM3'),
                     NAME('NAMA'), NAME('ONAM'), NAME('DNAM'), NAME('DATA')};
        ws.typedOrderPos = {0, 1, 2, 3, 4, 5, 6, 7, 8};
        if (!data.addWorldspace(ws)) {
            local.warnings.append(QStringLiteral("WRLD '%1' could not be added").arg(worldId));
            ++local.skipped;
        }
    }

    // Convert cells and split LAND records.
    for (const SourceCell& source : cells) {
        if (source.outCells.isEmpty())
            continue;
        const SourceLand* sourceLand = nullptr;
        const auto landIt = lands.constFind(gridKey(source.gridX, source.gridY));
        if (landIt != lands.constEnd())
            sourceLand = &landIt.value();

        for (const SourceCell::OutCell& outCell : source.outCells) {
            CellRecord cell;
            cell.blank();
            cell.initComponents();
            cell.editorId = outCell.editorId;
            cell.formId = outCell.cellFormId;
            cell.dataWidth = 1;
            cell.hasData = true;
            if (source.interior) {
                cell.flags = 1;
                cell.cellName = source.editorId;
                cell.hasFull = true;
                cell.cellX = 0;
                cell.cellY = 0;
                cell.hasXclc = false;
                cell.hasWaterHeight = source.hasWater;
                cell.waterHeight = source.waterHeight;
                cell.hasXclw = source.hasWater;
                cell.loadOrder = {NAME('EDID'), NAME('FULL'), NAME('DATA')};
                if (source.hasWater)
                    cell.loadOrder.append(NAME('XCLW'));
            } else {
                cell.flags = 0;
                cell.cellName = QStringLiteral("%1 (%2, %3)").arg(worldName).arg(outCell.gridX).arg(outCell.gridY);
                cell.hasFull = true;
                cell.cellX = static_cast<quint32>(static_cast<qint32>(outCell.gridX));
                cell.cellY = static_cast<quint32>(static_cast<qint32>(outCell.gridY));
                cell.hasXclc = true;
                cell.hasWaterHeight = true;
                cell.waterHeight = waterHeight;
                cell.hasXclw = true;
                cell.loadOrder = {NAME('EDID'), NAME('FULL'), NAME('DATA'), NAME('XCLC'), NAME('XCLW')};
            }
            if (!data.addCell(cell)) {
                local.warnings.append(QStringLiteral("CELL '%1' could not be added").arg(outCell.editorId));
                ++local.skipped;
                continue;
            }
            if (!source.interior)
                data.setCellParentWorldspace(outCell.cellFormId, worldFormId);
            ++local.cellsConverted;

            if (source.interior || outCell.landFormId == 0)
                continue;
            if (!sourceLand || !sourceLand->hasHeights) {
                local.warnings.append(QStringLiteral("LAND for CELL '%1' skipped: source LAND has no valid VHGT heights").arg(outCell.editorId));
                ++local.skipped;
                continue;
            }

            const int qx = outCell.gridX - 2 * source.gridX;
            const int qy = outCell.gridY - 2 * source.gridY;
            QVector<float> localHeights(kTes5Grid * kTes5Grid);
            for (int y = 0; y < kTes5Grid; ++y)
                for (int x = 0; x < kTes5Grid; ++x)
                    localHeights[y * kTes5Grid + x] =
                        sourceLand->heights[(qy * 32 + y) * kTes3Grid + (qx * 32 + x)];

            LandRecord land;
            land.blank();
            land.initComponents();
            land.editorId = QStringLiteral("LAND_") + outCell.editorId;
            land.formId = outCell.landFormId;
            land.cellX = outCell.gridX;
            land.cellY = outCell.gridY;
            land.flags = 0;
            WorldTerrainEditor::encodeLandHeights(land, localHeights, localHeights.value(0, 0.0f), false);
            // LandRecord stores baseHeight in game units for in-memory decoding, but
            // TES5 VHGT writes it verbatim as the 8-unit offset the game/engine multiplies by 8.
            land.baseHeight = localHeights.value(0, 0.0f) / 8.0f;
            if (land.heightExtra.size() != 3)
                land.heightExtra = QByteArray(3, '\0');
            land.hasNormalData = true;
            land.hasColorData = true;
            land.colorChannels = 3;
            if (!sourceLand->hasNormals) {
                WorldTerrainEditor::recomputeNormals(land, localHeights);
                local.warnings.append(QStringLiteral("LAND '%1': missing VNML normals recomputed").arg(land.editorId));
                ++local.approximated;
            }
            if (!sourceLand->hasColors) {
                local.warnings.append(QStringLiteral("LAND '%1': missing VCLR colors defaulted to white").arg(land.editorId));
                ++local.approximated;
            }
            for (int y = 0; y < kTes5Grid; ++y) {
                for (int x = 0; x < kTes5Grid; ++x) {
                    const int srcIndex = (qy * 32 + y) * kTes3Grid + (qx * 32 + x);
                    if (sourceLand->hasNormals) {
                        land.normalData[y][x].nx = sourceLand->normals.at(srcIndex * 3 + 0);
                        land.normalData[y][x].ny = sourceLand->normals.at(srcIndex * 3 + 1);
                        land.normalData[y][x].nz = sourceLand->normals.at(srcIndex * 3 + 2);
                    }
                    if (sourceLand->hasColors) {
                        land.colorData[y][x].r = static_cast<quint8>(sourceLand->colors.at(srcIndex * 3 + 0));
                        land.colorData[y][x].g = static_cast<quint8>(sourceLand->colors.at(srcIndex * 3 + 1));
                        land.colorData[y][x].b = static_cast<quint8>(sourceLand->colors.at(srcIndex * 3 + 2));
                    } else {
                        land.colorData[y][x] = LandRecord::Color{255, 255, 255, 0};
                    }
                }
            }
            land.loadOrder = {NAME('EDID'), NAME('VHGT'), NAME('VNML'), NAME('VCLR')};

            QStringList quadrantSummary;
            bool anyBtxt = false;
            bool warnedMissingLtex = false;
            for (int bq = 0; bq < 4; ++bq) {
                quint16 chosenIndex = 0;
                bool haveIndex = false;
                if (sourceLand->hasTextures) {
                    const int tileX = qx * 8 + ((bq & 1) ? 4 : 0);
                    const int tileY = qy * 8 + ((bq & 2) ? 4 : 0);
                    QHash<quint16, int> counts;
                    for (int ty = 0; ty < 4; ++ty) {
                        for (int tx = 0; tx < 4; ++tx) {
                            const int u = tileX + tx;
                            const int v = tileY + ty;
                            if (u < 0 || v < 0 || u >= 16 || v >= 16)
                                continue;
                            const quint16 tex = sourceLand->textures[v * 16 + u];
                            const int count = counts.value(tex, 0) + 1;
                            counts.insert(tex, count);
                            if (!haveIndex || count > counts.value(chosenIndex, 0) ||
                                (count == counts.value(chosenIndex, 0) && tex < chosenIndex)) {
                                chosenIndex = tex;
                                haveIndex = true;
                            }
                        }
                    }
                }
                const quint32 ltexFormId = haveIndex ? ltexIndexToFormId.value(chosenIndex, 0) : 0;
                if (ltexFormId == 0) {
                    if (!warnedMissingLtex) {
                        local.warnings.append(QStringLiteral("LAND '%1': VTEX->BTXT quadrant texture index %2 has no migrated LTEX; BTXT quadrant %3 skipped")
                                                  .arg(land.editorId).arg(chosenIndex).arg(bq));
                        ++local.skipped;
                        warnedMissingLtex = true;
                    }
                    continue;
                }
                QByteArray btxt(8, '\0');
                putU32(btxt, 0, ltexFormId);
                btxt[4] = static_cast<char>(static_cast<quint8>(bq));
                appendRaw(land.rawSubRecords, NAME('BTXT'), btxt);
                land.loadOrder.append(NAME('BTXT'));
                quadrantSummary.append(QStringLiteral("q%1=%2->0x%3")
                                           .arg(bq)
                                           .arg(chosenIndex)
                                           .arg(ltexFormId, 8, 16, QLatin1Char('0')));
                anyBtxt = true;
            }
            if (anyBtxt) {
                local.warnings.append(QStringLiteral("LAND '%1': VTEX->BTXT approximation wrote 4 quadrant base textures (%2); 16x16 TES3 tile detail collapsed")
                                          .arg(land.editorId, quadrantSummary.join(QStringLiteral(", "))));
                ++local.approximated;
            }
            if (!data.addLand(land)) {
                local.warnings.append(QStringLiteral("LAND '%1' could not be added").arg(land.editorId));
                ++local.skipped;
                continue;
            }
            data.setRecordParentCell(NAME('LAND'), land.formId, outCell.cellFormId);
            ++local.landCellsWritten;
        }
    }

    // References (REFR) with XTEL links.
    for (const PendingRef& pending : pendingRefs) {
        RefrRecord ref;
        ref.blank();
        ref.formId = pending.formId;
        ref.editorId.clear();
        ref.baseId = pending.baseFormId;
        ref.posX = pending.source.posX;
        ref.posY = pending.source.posY;
        ref.posZ = pending.source.posZ;
        ref.rotX = pending.source.rotX;
        ref.rotY = pending.source.rotY;
        ref.rotZ = pending.source.rotZ;
        ref.scale = std::isfinite(pending.source.scale) ? pending.source.scale : 1.0f;
        ref.owner = pending.ownerFormId;
        ref.lockLevel = 0;
        ref.initiallyDisabled = false;
        ref.rawSubRecords = pending.raws;
        if (!data.addRef(ref)) {
            local.warnings.append(QStringLiteral("REFR for base '%1' in cell '%2' could not be added")
                                      .arg(pending.source.baseId, pending.sourceCell->editorId));
            ++local.skipped;
            continue;
        }
        data.setRefrParentCell(ref.formId, pending.cellFormId);
        ++local.refsConverted;
    }

    // Save the staged TES5 plugin. Document::save uses QSaveFile internally.
    document.save(outputPath);
    const QFileInfo savedInfo(outputPath);
    if (!savedInfo.exists() || savedInfo.size() == 0)
        return finish(false, QStringLiteral("Failed to save TES5 plugin '%1'").arg(outputPath));

    return finish(true, QString());
}
