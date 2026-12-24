// OpenCK v3.0 M31 acceptance test: reusable TES3 -> TES5 migration engine.
// Builds a synthetic creator TES3 plugin, runs migrateTes3ToTes5, validates the
// report, TES5 header/records, exact split LAND quadrants/seams, XTEL links,
// retail-master guards, and loads the result in openck_engine.exe headless.
#include <QtTest>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSaveFile>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>

#include "src/model/doc/document.hpp"
#include "src/model/tools/tes3to5migrator.hpp"
#include "src/model/world/data.hpp"

#include "libs/files/esm/esmwriter.hpp"
#include "libs/files/esm/records.hpp"
#include "libs/files/nif/nifparser.hpp"
#include "logger.hpp"

namespace {

constexpr int kTes3Grid = 65;
constexpr int kTes3Verts = kTes3Grid * kTes3Grid;
constexpr float kWaterHeight = -64.0f;

quint16 rdU16(const QByteArray& b, int off)
{
    return static_cast<quint16>(static_cast<quint8>(b.at(off)) |
                                (static_cast<quint16>(static_cast<quint8>(b.at(off + 1))) << 8));
}

quint32 rdU32(const QByteArray& b, int off)
{
    return static_cast<quint32>(static_cast<quint8>(b.at(off))) |
           (static_cast<quint32>(static_cast<quint8>(b.at(off + 1))) << 8) |
           (static_cast<quint32>(static_cast<quint8>(b.at(off + 2))) << 16) |
           (static_cast<quint32>(static_cast<quint8>(b.at(off + 3))) << 24);
}

qint32 rdI32(const QByteArray& b, int off) { return static_cast<qint32>(rdU32(b, off)); }

float rdF32(const QByteArray& b, int off)
{
    const quint32 bits = rdU32(b, off);
    float v = 0.0f;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
}

void wrU16(QByteArray& b, int off, quint16 v)
{
    b[off] = static_cast<char>(v & 0xffu);
    b[off + 1] = static_cast<char>((v >> 8) & 0xffu);
}

void wrU32(QByteArray& b, int off, quint32 v)
{
    b[off] = static_cast<char>(v & 0xffu);
    b[off + 1] = static_cast<char>((v >> 8) & 0xffu);
    b[off + 2] = static_cast<char>((v >> 16) & 0xffu);
    b[off + 3] = static_cast<char>((v >> 24) & 0xffu);
}

void wrI32(QByteArray& b, int off, qint32 v) { wrU32(b, off, static_cast<quint32>(v)); }

void wrF32(QByteArray& b, int off, float v)
{
    quint32 bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    wrU32(b, off, bits);
}

void appendU32(QByteArray& b, quint32 v)
{
    b.append(static_cast<char>(v & 0xffu));
    b.append(static_cast<char>((v >> 8) & 0xffu));
    b.append(static_cast<char>((v >> 16) & 0xffu));
    b.append(static_cast<char>((v >> 24) & 0xffu));
}

void appendU16(QByteArray& b, quint16 v)
{
    b.append(static_cast<char>(v & 0xffu));
    b.append(static_cast<char>((v >> 8) & 0xffu));
}

void appendI32(QByteArray& b, qint32 v) { appendU32(b, static_cast<quint32>(v)); }

void appendF32(QByteArray& b, float v)
{
    quint32 bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    appendU32(b, bits);
}

void appendSizedString(QByteArray& b, const QString& s)
{
    const QByteArray raw = s.toLatin1();
    appendU32(b, static_cast<quint32>(raw.size()));
    b.append(raw);
}

// Synthetic NetImmerse 4.0.0.2 static quad (4 vertices, 2 triangles) with
// normals, UVs, and a NiTexturingProperty -> NiSourceTexture path. Block 0 is
// the NiNode root because NifParser expects the root at block 0. When skinned
// is true a valid NiSkinInstance block is included so the migrator's block scan
// has to skip the mesh instead of upgrading it.
QByteArray buildNetImmerse4Nif(const QString& texturePath, bool skinned)
{
    QByteArray out;
    out.append("NetImmerse File Format, Version 4.0.0.2\n");
    appendU32(out, 0x04000002u);
    appendU32(out, skinned ? 6u : 5u);

    auto appendObjectNet = [](QByteArray& b, const QString& name) {
        appendSizedString(b, name);
        appendI32(b, -1); // extra data
        appendI32(b, -1); // controller
    };
    auto appendAvObject = [](QByteArray& b, quint32 propCount, qint32 propRef) {
        appendU16(b, 0); // flags
        appendF32(b, 0.0f); appendF32(b, 0.0f); appendF32(b, 0.0f); // translation
        const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        for (float v : identity)
            appendF32(b, v);
        appendF32(b, 1.0f); // scale
        appendF32(b, 0.0f); appendF32(b, 0.0f); appendF32(b, 0.0f); // velocity
        appendU32(b, propCount);
        if (propCount > 0)
            appendI32(b, propRef);
        appendU32(b, 0); // no bounded volume
    };

    // 0: NiNode root with child shape 1.
    {
        QByteArray n;
        appendObjectNet(n, QStringLiteral("M33_StaticRoot"));
        appendAvObject(n, 0, -1);
        appendU32(n, 1);
        appendI32(n, 1);
        appendU32(n, 0);
        appendSizedString(out, "NiNode");
        out.append(n);
    }
    // 1: NiTriShape referencing data 2, skin 5 (or none), property 3.
    {
        QByteArray s;
        appendObjectNet(s, QStringLiteral("M33_StaticShape"));
        appendAvObject(s, 1, 3);
        appendI32(s, 2);
        appendI32(s, skinned ? 5 : -1);
        appendSizedString(out, "NiTriShape");
        out.append(s);
    }
    // 2: NiTriShapeData
    {
        QByteArray d;
        appendU16(d, 4); // vertices
        appendI32(d, 1);
        const float verts[12] = {-50, -50, 0, 50, -50, 0, 50, 50, 0, -50, 50, 0};
        for (float v : verts)
            appendF32(d, v);
        appendI32(d, 1); // normals
        const float normals[12] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
        for (float v : normals)
            appendF32(d, v);
        appendF32(d, 0.0f); appendF32(d, 0.0f); appendF32(d, 0.0f); appendF32(d, 10.0f);
        appendI32(d, 0); // vertex colors
        appendU16(d, 1); // data flags: one UV set
        appendI32(d, 1); // has UV
        const float uvs[8] = {0, 0, 1, 0, 1, 1, 0, 1};
        for (float v : uvs)
            appendF32(d, v);
        appendU16(d, 2); // triangles
        appendU32(d, 6); // triangle points
        const quint16 indices[6] = {0, 1, 2, 0, 2, 3};
        for (quint16 i : indices)
            appendU16(d, i);
        appendU16(d, 0); // match groups
        appendSizedString(out, "NiTriShapeData");
        out.append(d);
    }
    // 3: NiTexturingProperty with base texture slot pointing at block 4.
    {
        QByteArray t;
        appendObjectNet(t, QString());
        appendU16(t, 0); // flags
        appendU32(t, 0); // apply mode
        appendU32(t, 1); // texture count
        appendU32(t, 1); // base slot present
        appendI32(t, 4); // source texture
        appendU32(t, 0); // clamp
        appendU32(t, 0); // filter
        appendU32(t, 0); // uv set
        appendU16(t, 0); appendU16(t, 0); // PS2 fields
        appendU16(t, 0); // pre-10.1 trailing short
        appendSizedString(out, "NiTexturingProperty");
        out.append(t);
    }
    // 4: NiSourceTexture
    {
        QByteArray t;
        appendObjectNet(t, QString());
        t.append(static_cast<char>(1)); // external texture
        appendSizedString(t, texturePath);
        for (int i = 0; i < 12; ++i)
            t.append('\0'); // format prefs
        t.append(static_cast<char>(1)); // is static
        appendSizedString(out, "NiSourceTexture");
        out.append(t);
    }
    if (skinned) {
        // 5: NiSkinInstance (data ref, skeleton root, bone refs).
        QByteArray skin;
        appendI32(skin, -1);
        appendI32(skin, -1);
        appendU32(skin, 0);
        appendSizedString(out, "NiSkinInstance");
        out.append(skin);
    }
    appendU32(out, 1); // root count
    appendI32(out, 0); // root block
    return out;
}

QByteArray zBytes(const QString& s)
{
    QByteArray b = s.toUtf8();
    b.append('\0');
    return b;
}

QByteArray fixedBytes(const QString& s, int width)
{
    QByteArray b(width, '\0');
    const QByteArray raw = s.toUtf8();
    std::memcpy(b.data(), raw.constData(), static_cast<size_t>(std::min(width, static_cast<int>(raw.size()))));
    return b;
}

QString tempPath(const QString& name)
{
    return QDir::tempPath() + QLatin1Char('/') + name;
}

float fixtureHeight(int vx, int vy)
{
    const double raw = 120.0 + 40.0 * std::sin(vx * 0.15) + 25.0 * std::cos(vy * 0.11);
    return static_cast<float>(std::round(raw / 8.0) * 8.0);
}

QByteArray fixtureNormal(int vx, int vy)
{
    QByteArray n(3, '\0');
    n[0] = static_cast<char>(static_cast<qint8>(((vx * 7 + vy * 3) % 201) - 100));
    n[1] = static_cast<char>(static_cast<qint8>(((vx * 5 - vy * 11) % 201) - 100));
    n[2] = static_cast<char>(static_cast<qint8>(100 + ((vx + vy) % 27)));
    return n;
}

QByteArray fixtureColor(int vx, int vy)
{
    QByteArray c(3, '\0');
    c[0] = static_cast<char>(static_cast<quint8>((vx * 3 + vy) & 0xff));
    c[1] = static_cast<char>(static_cast<quint8>((vx + vy * 5) & 0xff));
    c[2] = static_cast<char>(static_cast<quint8>((vx * 2 + vy * 7) & 0xff));
    return c;
}

QByteArray buildTes3Vhgt(int gx, int gy)
{
    QVector<float> heights(kTes3Verts);
    for (int y = 0; y < kTes3Grid; ++y)
        for (int x = 0; x < kTes3Grid; ++x)
            heights[y * kTes3Grid + x] = fixtureHeight(gx * 64 + x, gy * 64 + y);
    QByteArray vhgt(4 + kTes3Verts + 3, '\0');
    const float offsetUnits = heights[0] / 8.0f;
    wrF32(vhgt, 0, offsetUnits);
    float rowUnits = offsetUnits;
    for (int y = 0; y < kTes3Grid; ++y) {
        const float targetRow = heights[y * kTes3Grid] / 8.0f;
        int deltaRow = static_cast<int>(std::lround(targetRow - rowUnits));
        deltaRow = std::clamp(deltaRow, -128, 127);
        vhgt[4 + y * kTes3Grid] = static_cast<char>(static_cast<qint8>(deltaRow));
        rowUnits += static_cast<float>(deltaRow);
        float colUnits = rowUnits;
        for (int x = 1; x < kTes3Grid; ++x) {
            const float target = heights[y * kTes3Grid + x] / 8.0f;
            int delta = static_cast<int>(std::lround(target - colUnits));
            delta = std::clamp(delta, -128, 127);
            vhgt[4 + y * kTes3Grid + x] = static_cast<char>(static_cast<qint8>(delta));
            colUnits += static_cast<float>(delta);
        }
    }
    return vhgt;
}

QByteArray buildTes3Vnml(int gx, int gy)
{
    QByteArray out(kTes3Verts * 3, '\0');
    for (int y = 0; y < kTes3Grid; ++y)
        for (int x = 0; x < kTes3Grid; ++x) {
            const QByteArray n = fixtureNormal(gx * 64 + x, gy * 64 + y);
            const int off = (y * kTes3Grid + x) * 3;
            out[off] = n[0];
            out[off + 1] = n[1];
            out[off + 2] = n[2];
        }
    return out;
}

QByteArray buildTes3Vclr(int gx, int gy)
{
    QByteArray out(kTes3Verts * 3, '\0');
    for (int y = 0; y < kTes3Grid; ++y)
        for (int x = 0; x < kTes3Grid; ++x) {
            const QByteArray c = fixtureColor(gx * 64 + x, gy * 64 + y);
            const int off = (y * kTes3Grid + x) * 3;
            out[off] = c[0];
            out[off + 1] = c[1];
            out[off + 2] = c[2];
        }
    return out;
}

QByteArray buildTes3Vtex(int gx, int gy)
{
    QByteArray out(16 * 16 * 2, '\0');
    for (int ty = 0; ty < 16; ++ty)
        for (int tx = 0; tx < 16; ++tx) {
            const int absTileX = gx * 16 + tx;
            const int absTileY = gy * 16 + ty;
            const quint16 index = static_cast<quint16>(((absTileX / 4 + absTileY / 4) % 2) + 1);
            wrU16(out, (ty * 16 + tx) * 2, index);
        }
    return out;
}

struct Tes3Sub
{
    NAME name;
    QByteArray data;
};

Tes3Sub sub(NAME name, const QByteArray& data) { return {name, data}; }
Tes3Sub subZ(NAME name, const QString& text) { return {name, zBytes(text)}; }

void writeRec(ESMWriter& writer, NAME code, const QVector<Tes3Sub>& subs)
{
    RecHeader h;
    writer.startRecord(code, h);
    for (const Tes3Sub& s : subs) {
        RawSubRecord raw;
        raw.name = s.name;
        raw.data = s.data;
        writer.writeRawSubRecord(raw);
    }
    writer.endRecord();
}

void appendRef(QVector<Tes3Sub>& subs, quint32 refNum, const QString& baseId,
               float x, float y, float z, float rx, float ry, float rz, float scale = 1.0f,
               const QString& owner = QString(), const QString& dodtCell = QString(),
               const float* dodt = nullptr)
{
    QByteArray frmr(4, '\0');
    wrU32(frmr, 0, refNum);
    subs.append(sub(NAME('FRMR'), frmr));
    subs.append(subZ(NAME('NAME'), baseId));
    if (std::fabs(scale - 1.0f) > 1.0e-6f) {
        QByteArray xscl(4, '\0');
        wrF32(xscl, 0, scale);
        subs.append(sub(NAME('XSCL'), xscl));
    }
    QByteArray data(24, '\0');
    wrF32(data, 0, x);
    wrF32(data, 4, y);
    wrF32(data, 8, z);
    wrF32(data, 12, rx);
    wrF32(data, 16, ry);
    wrF32(data, 20, rz);
    subs.append(sub(NAME('DATA'), data));
    if (!owner.isEmpty())
        subs.append(subZ(NAME('ANAM'), owner));
    if (dodt) {
        QByteArray d(24, '\0');
        for (int i = 0; i < 6; ++i)
            wrF32(d, i * 4, dodt[i]);
        subs.append(sub(NAME('DODT'), d));
        if (!dodtCell.isEmpty())
            subs.append(subZ(NAME('DNAM'), dodtCell));
    }
}

bool writeSyntheticTes3Plugin(const QString& path, QString* error)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        *error = QStringLiteral("cannot open fixture for writing: %1").arg(path);
        return false;
    }
    ESMWriter writer;
    writer.setTes3(true);
    writer.setVersion(1.3f);
    writer.setAuthor(QStringLiteral("OpenCK M31 Test"));
    writer.setDescription(QStringLiteral("Synthetic TES3 migration fixture"));
    writer.setTes3FileType(2);
    writer.save(file);

    // 1-2: LTEX indices 0/1 (allocated first: 0x800, 0x801).
    for (int i = 0; i < 2; ++i) {
        const QString id = i == 0 ? QStringLiteral("M31_Dirt") : QStringLiteral("M31_Stone");
        QByteArray intv(4, '\0');
        wrU32(intv, 0, static_cast<quint32>(i));
        writeRec(writer, NAME('LTEX'), {
            subZ(NAME('NAME'), id), sub(NAME('INTV'), intv),
            subZ(NAME('DATA'), i == 0 ? QStringLiteral("textures\\m31\\dirt.dds")
                                      : QStringLiteral("textures\\m31\\stone.dds")),
        });
    }

    // STAT
    writeRec(writer, NAME('STAT'), {
        subZ(NAME('NAME'), QStringLiteral("M31_Statue")),
        sub(NAME('MODL'), zBytes(QStringLiteral("meshes\\m31\\statue.nif"))),
        subZ(NAME('SCRI'), QStringLiteral("M31_StatueScript")),
    });

    // DOOR
    writeRec(writer, NAME('DOOR'), {
        subZ(NAME('NAME'), QStringLiteral("M31_Door")),
        sub(NAME('MODL'), zBytes(QStringLiteral("meshes\\m31\\door.nif"))),
        subZ(NAME('FNAM'), QStringLiteral("M31 Door")),
        subZ(NAME('SNAM'), QStringLiteral("Door Open")),
    });

    // CONT with CNDT/FLAG/NPCO.
    {
        QByteArray cndt(4, '\0');
        wrF32(cndt, 0, 50.0f);
        QByteArray flag(4, '\0');
        wrU32(flag, 0, 8);
        QByteArray npco(36, '\0');
        wrI32(npco, 0, 2);
        npco.replace(4, 32, fixedBytes(QStringLiteral("M31_Statue"), 32));
        writeRec(writer, NAME('CONT'), {
            subZ(NAME('NAME'), QStringLiteral("M31_Chest")),
            sub(NAME('MODL'), zBytes(QStringLiteral("meshes\\m31\\chest.nif"))),
            subZ(NAME('FNAM'), QStringLiteral("M31 Chest")),
            sub(NAME('CNDT'), cndt), sub(NAME('FLAG'), flag), sub(NAME('NPCO'), npco),
            subZ(NAME('SCRI'), QStringLiteral("M31_ChestScript")),
        });
    }

    // WEAP
    {
        QByteArray wpdt(32, '\0');
        wrF32(wpdt, 0, 8.0f);
        wrU32(wpdt, 4, 120);
        wrU16(wpdt, 8, 1);
        wrU16(wpdt, 10, 600);
        wrF32(wpdt, 12, 1.25f);
        wrF32(wpdt, 16, 1.05f);
        wrU16(wpdt, 20, 10);
        wpdt[22] = 1; wpdt[23] = 12;
        wpdt[24] = 2; wpdt[25] = 15;
        wpdt[26] = 3; wpdt[27] = 10;
        wrU32(wpdt, 28, 1);
        writeRec(writer, NAME('WEAP'), {
            subZ(NAME('NAME'), QStringLiteral("M31_Sword")),
            sub(NAME('MODL'), zBytes(QStringLiteral("meshes\\m31\\sword.nif"))),
            subZ(NAME('FNAM'), QStringLiteral("M31 Sword")),
            sub(NAME('WPDT'), wpdt),
            sub(NAME('ITEX'), zBytes(QStringLiteral("textures\\m31\\sword.dds"))),
            subZ(NAME('ENAM'), QStringLiteral("M31_Enchant")),
        });
    }

    // ARMO
    {
        QByteArray aodt(24, '\0');
        wrU32(aodt, 0, 8);
        wrF32(aodt, 4, 12.0f);
        wrU32(aodt, 8, 200);
        wrU32(aodt, 12, 800);
        wrU32(aodt, 16, 20);
        wrU32(aodt, 20, 45);
        QByteArray indx(1, '\0');
        indx[0] = 10;
        writeRec(writer, NAME('ARMO'), {
            subZ(NAME('NAME'), QStringLiteral("M31_Shield")),
            sub(NAME('MODL'), zBytes(QStringLiteral("meshes\\m31\\shield.nif"))),
            subZ(NAME('FNAM'), QStringLiteral("M31 Shield")),
            sub(NAME('AODT'), aodt),
            sub(NAME('ITEX'), zBytes(QStringLiteral("textures\\m31\\shield.dds"))),
            sub(NAME('INDX'), indx),
            subZ(NAME('BNAM'), QStringLiteral("M31_MaleShield")),
            subZ(NAME('CNAM'), QStringLiteral("M31_FemaleShield")),
        });
    }

    // CLOT
    {
        QByteArray ctdt(12, '\0');
        wrU32(ctdt, 0, 4);
        wrF32(ctdt, 4, 1.5f);
        wrU16(ctdt, 8, 25);
        wrU16(ctdt, 10, 5);
        writeRec(writer, NAME('CLOT'), {
            subZ(NAME('NAME'), QStringLiteral("M31_Robe")),
            sub(NAME('MODL'), zBytes(QStringLiteral("meshes\\m31\\robe.nif"))),
            subZ(NAME('FNAM'), QStringLiteral("M31 Robe")),
            sub(NAME('CTDT'), ctdt),
            sub(NAME('ITEX'), zBytes(QStringLiteral("textures\\m31\\robe.dds"))),
        });
    }

    // ALCH
    {
        QByteArray aldt(12, '\0');
        wrF32(aldt, 0, 0.5f);
        wrU32(aldt, 4, 40);
        wrU32(aldt, 8, 1);
        writeRec(writer, NAME('ALCH'), {
            subZ(NAME('NAME'), QStringLiteral("M31_Potion")),
            sub(NAME('MODL'), zBytes(QStringLiteral("meshes\\m31\\potion.nif"))),
            subZ(NAME('FNAM'), QStringLiteral("M31 Potion")),
            sub(NAME('ALDT'), aldt),
            sub(NAME('ITEX'), zBytes(QStringLiteral("textures\\m31\\potion.dds"))),
            sub(NAME('ENAM'), QByteArray(24, '\0')),
        });
    }

    // INGR
    {
        QByteArray irdt(56, '\0');
        wrF32(irdt, 0, 0.2f);
        wrU32(irdt, 4, 5);
        for (int i = 0; i < 4; ++i)
            wrI32(irdt, 8 + i * 4, i == 0 ? 10 : -1);
        writeRec(writer, NAME('INGR'), {
            subZ(NAME('NAME'), QStringLiteral("M31_Herb")),
            sub(NAME('MODL'), zBytes(QStringLiteral("meshes\\m31\\herb.nif"))),
            subZ(NAME('FNAM'), QStringLiteral("M31 Herb")),
            sub(NAME('IRDT'), irdt),
            sub(NAME('ITEX'), zBytes(QStringLiteral("textures\\m31\\herb.dds"))),
        });
    }

    // MISC
    {
        QByteArray mcdt(12, '\0');
        wrF32(mcdt, 0, 0.4f);
        wrU32(mcdt, 4, 3);
        wrU32(mcdt, 8, 0);
        writeRec(writer, NAME('MISC'), {
            subZ(NAME('NAME'), QStringLiteral("M31_Mug")),
            sub(NAME('MODL'), zBytes(QStringLiteral("meshes\\m31\\mug.nif"))),
            subZ(NAME('FNAM'), QStringLiteral("M31 Mug")),
            sub(NAME('MCDT'), mcdt),
            sub(NAME('ITEX'), zBytes(QStringLiteral("textures\\m31\\mug.dds"))),
        });
    }

    // BOOK
    {
        QByteArray bkdt(20, '\0');
        wrF32(bkdt, 0, 2.0f);
        wrU32(bkdt, 4, 50);
        wrU32(bkdt, 8, 0);
        wrI32(bkdt, 12, -1);
        wrU32(bkdt, 16, 0);
        writeRec(writer, NAME('BOOK'), {
            subZ(NAME('NAME'), QStringLiteral("M31_Tome")),
            sub(NAME('MODL'), zBytes(QStringLiteral("meshes\\m31\\tome.nif"))),
            subZ(NAME('FNAM'), QStringLiteral("M31 Tome")),
            sub(NAME('BKDT'), bkdt),
            sub(NAME('ITEX'), zBytes(QStringLiteral("textures\\m31\\tome.dds"))),
            subZ(NAME('TEXT'), QStringLiteral("M31 book text")),
        });
    }

    // LIGH
    {
        QByteArray lhdt(24, '\0');
        wrF32(lhdt, 0, 1.0f);
        wrU32(lhdt, 4, 15);
        wrI32(lhdt, 8, -1);
        wrU32(lhdt, 12, 128);
        wrU32(lhdt, 16, 0x00ffaau);
        wrU32(lhdt, 20, 0x8);
        writeRec(writer, NAME('LIGH'), {
            subZ(NAME('NAME'), QStringLiteral("M31_Lamp")),
            sub(NAME('MODL'), zBytes(QStringLiteral("meshes\\m31\\lamp.nif"))),
            subZ(NAME('FNAM'), QStringLiteral("M31 Lamp")),
            sub(NAME('ITEX'), zBytes(QStringLiteral("textures\\m31\\lamp.dds"))),
            sub(NAME('LHDT'), lhdt),
            subZ(NAME('SNAM'), QStringLiteral("Light Hum")),
        });
    }

    // CREA -> approximated NPC_
    {
        QByteArray npdt(96, '\0');
        wrU32(npdt, 0, 0);
        wrU32(npdt, 4, 2);
        wrU32(npdt, 40, 25);
        wrU32(npdt, 44, 0);
        wrU32(npdt, 48, 40);
        wrU32(npdt, 52, 10);
        wrU32(npdt, 56, 20);
        wrU32(npdt, 60, 10);
        wrU32(npdt, 64, 15);
        wrU32(npdt, 92, 0);
        QByteArray flag(4, '\0');
        wrU32(flag, 0, 0x2);
        QByteArray npco(36, '\0');
        wrI32(npco, 0, 1);
        npco.replace(4, 32, fixedBytes(QStringLiteral("M31_Mug"), 32));
        writeRec(writer, NAME('CREA'), {
            subZ(NAME('NAME'), QStringLiteral("M31_Bug")),
            sub(NAME('MODL'), zBytes(QStringLiteral("meshes\\m31\\bug.nif"))),
            subZ(NAME('FNAM'), QStringLiteral("M31 Bug")),
            sub(NAME('NPDT'), npdt),
            sub(NAME('FLAG'), flag),
            sub(NAME('NPCO'), npco),
        });
    }

    // NPC_
    {
        QByteArray npdt(52, '\0');
        wrU16(npdt, 0, 5);
        for (int i = 0; i < 8; ++i)
            npdt[2 + i] = static_cast<char>(40 + i);
        for (int i = 0; i < 27; ++i)
            npdt[10 + i] = static_cast<char>(30 + i);
        wrU16(npdt, 38, 80);
        wrU16(npdt, 40, 20);
        wrU16(npdt, 42, 100);
        npdt[44] = 50;
        npdt[45] = 10;
        wrU32(npdt, 48, 30);
        QByteArray flag(4, '\0');
        wrU32(flag, 0, 0x10);
        QByteArray npco(36, '\0');
        wrI32(npco, 0, 1);
        npco.replace(4, 32, fixedBytes(QStringLiteral("M31_Sword"), 32));
        QByteArray aiw(14, '\0');
        wrU16(aiw, 0, 256);
        wrU16(aiw, 2, 2);
        aiw[4] = 0;
        std::memcpy(aiw.data() + 5, "idle0000", 8);
        aiw[13] = 1;
        QByteArray ait(16, '\0');
        wrF32(ait, 0, 1000.0f);
        wrF32(ait, 4, 2000.0f);
        wrF32(ait, 8, 128.0f);
        ait[12] = 0;
        writeRec(writer, NAME('NPC_'), {
            subZ(NAME('NAME'), QStringLiteral("M31_Guard")),
            sub(NAME('MODL'), zBytes(QStringLiteral("meshes\\m31\\guard.nif"))),
            subZ(NAME('FNAM'), QStringLiteral("M31 Guard")),
            sub(NAME('NPDT'), npdt),
            sub(NAME('FLAG'), flag),
            sub(NAME('NPCO'), npco),
            sub(NAME('NPCS'), fixedBytes(QStringLiteral("M31_Spell"), 32)),
            subZ(NAME('RNAM'), QStringLiteral("M31_Race")),
            subZ(NAME('CNAM'), QStringLiteral("M31_Class")),
            subZ(NAME('ANAM'), QStringLiteral("M31_Faction")),
            subZ(NAME('BNAM'), QStringLiteral("M31_Head")),
            subZ(NAME('KNAM'), QStringLiteral("M31_Hair")),
            sub(NAME('AI_W'), aiw),
            sub(NAME('AI_T'), ait),
            subZ(NAME('CNDT'), QStringLiteral("M31_World_Cell_0_0")),
        });
    }

    // M32: SCPT with core MWScript constructs plus one unsupported command.
    writeRec(writer, NAME('SCPT'), {
        subZ(NAME('NAME'), QStringLiteral("M31_Script")),
        subZ(NAME('TEXT'), QStringLiteral(
            "Begin M31_Script\n"
            "short doOnce\n"
            "if ( Journal \"M31_JournalQuest\" >= 10 )\n"
            "  MessageBox \"Quest stage ten\"\n"
            "  Player->AddItem \"M31_Sword\" 1\n"
            "elseif ( doOnce == 1 )\n"
            "  MessageBox \"Already done\"\n"
            "else\n"
            "  MessageBox \"First time\"\n"
            "endif\n"
            "set doOnce to 1\n"
            "set stage to GetJournalIndex \"M31_JournalQuest\"\n"
            "set count to GetItemCount \"M31_Sword\"\n"
            "RemoveItem \"M31_Sword\" 1\n"
            "Journal \"M31_JournalQuest\" 20\n"
            "Cast \"M31_Spell\" M31_Guard\n"
            "End M31_Script\n")),
    });

    // M32: journal DIAL (type 4) with stages 10/20 -> QUST.
    {
        QByteArray journalData(1, '\0');
        journalData[0] = 4;
        writeRec(writer, NAME('DIAL'), {
            subZ(NAME('NAME'), QStringLiteral("M31_JournalQuest")),
            sub(NAME('DATA'), journalData),
        });
        for (int stage : {10, 20}) {
            QVector<Tes3Sub> info;
            info.append(subZ(NAME('INAM'), QString::number(stage)));
            QByteArray data(12, '\0');
            wrU32(data, 0, 4);
            wrI32(data, 4, stage);
            data[8] = static_cast<char>(static_cast<qint8>(-1));
            data[9] = static_cast<char>(static_cast<qint8>(-1));
            data[10] = static_cast<char>(static_cast<qint8>(-1));
            info.append(sub(NAME('DATA'), data));
            info.append(subZ(NAME('NAME'), stage == 10 ? QStringLiteral("Stage ten log")
                                                       : QStringLiteral("Stage twenty log")));
            writeRec(writer, NAME('INFO'), info);
        }
    }

    // M32: greeting DIAL/INFO with SCVR Journal/Item/NotRace + one unmapped
    // NotLocal rule, plus a BNAM result fragment and a topic DIAL/INFO.
    {
        QByteArray greetingData(1, '\0');
        greetingData[0] = 2;
        writeRec(writer, NAME('DIAL'), {
            subZ(NAME('NAME'), QStringLiteral("M31_Greeting")),
            sub(NAME('DATA'), greetingData),
        });
        QVector<Tes3Sub> info;
        info.append(subZ(NAME('INAM'), QStringLiteral("1")));
        info.append(subZ(NAME('ONAM'), QStringLiteral("M31_Guard")));
        QByteArray data(12, '\0');
        wrU32(data, 0, 2);
        wrI32(data, 4, 30);
        data[8] = static_cast<char>(static_cast<qint8>(-1));
        data[9] = 0;
        data[10] = static_cast<char>(static_cast<qint8>(-1));
        info.append(sub(NAME('DATA'), data));
        info.append(subZ(NAME('NAME'), QStringLiteral("Greetings, traveler.")));
        auto appendScvrInt = [&](const QString& rule, qint32 value) {
            info.append(subZ(NAME('SCVR'), rule));
            QByteArray intv(4, '\0');
            wrI32(intv, 0, value);
            info.append(sub(NAME('INTV'), intv));
        };
        appendScvrInt(QStringLiteral("04JX3M31_JournalQuest"), 10);
        appendScvrInt(QStringLiteral("05IX0M31_Sword"), 1);
        appendScvrInt(QStringLiteral("0ARX0M31_Race"), 1);
        appendScvrInt(QStringLiteral("0CsX0M31_Local"), 1);
        info.append(subZ(NAME('BNAM'), QStringLiteral("Journal \"M31_JournalQuest\" 10")));
        writeRec(writer, NAME('INFO'), info);

        QByteArray topicData(1, '\0');
        topicData[0] = 0;
        writeRec(writer, NAME('DIAL'), {
            subZ(NAME('NAME'), QStringLiteral("M31_Topic")),
            sub(NAME('DATA'), topicData),
        });
        QVector<Tes3Sub> topicInfo;
        topicInfo.append(subZ(NAME('INAM'), QStringLiteral("1")));
        QByteArray topicInfoData(12, '\0');
        wrU32(topicInfoData, 0, 0);
        wrI32(topicInfoData, 4, 0);
        topicInfoData[8] = static_cast<char>(static_cast<qint8>(-1));
        topicInfoData[9] = static_cast<char>(static_cast<qint8>(-1));
        topicInfoData[10] = static_cast<char>(static_cast<qint8>(-1));
        topicInfo.append(sub(NAME('DATA'), topicInfoData));
        topicInfo.append(subZ(NAME('NAME'), QStringLiteral("Topic response")));
        topicInfo.append(subZ(NAME('SCVR'), QStringLiteral("05IX0M31_Sword")));
        QByteArray topicIntv(4, '\0');
        wrI32(topicIntv, 0, 1);
        topicInfo.append(sub(NAME('INTV'), topicIntv));
        writeRec(writer, NAME('INFO'), topicInfo);
    }

    // Exterior cells: 2x2 source grid -> 4x4 TES5 cells after 2x2 split.
    const float extDoorDodt[6] = {64.0f, 32.0f, 16.0f, 0.0f, 0.0f, 0.3f};
    for (int gy = 0; gy < 2; ++gy) {
        for (int gx = 0; gx < 2; ++gx) {
            QVector<Tes3Sub> subs;
            subs.append(subZ(NAME('NAME'), QStringLiteral("M31_World_Cell_%1_%2").arg(gx).arg(gy)));
            QByteArray cellData(12, '\0');
            wrU32(cellData, 0, 0);
            wrI32(cellData, 4, gx);
            wrI32(cellData, 8, gy);
            subs.append(sub(NAME('DATA'), cellData));
            QByteArray whgt(4, '\0');
            wrF32(whgt, 0, kWaterHeight);
            subs.append(sub(NAME('WHGT'), whgt));
            if (gx == 0 && gy == 0) {
                appendRef(subs, 1, QStringLiteral("M31_Statue"), 4500.0f, 4500.0f, 128.0f,
                          0.0f, 0.0f, 0.5f, 1.5f, QStringLiteral("M31_Guard"));
                const float doorPos[6] = {1000.0f, 1000.0f, 128.0f, 0.0f, 0.0f, 0.2f};
                (void)doorPos;
                appendRef(subs, 2, QStringLiteral("M31_Door"), 1000.0f, 1000.0f, 128.0f,
                          0.0f, 0.0f, 0.2f, 1.0f, QString(), QStringLiteral("M31_Interior"), extDoorDodt);
            } else if (gx == 1 && gy == 0) {
                appendRef(subs, 3, QStringLiteral("M31_Statue"), 8200.0f, 2000.0f, 128.0f,
                          0.0f, 0.0f, 0.1f);
            } else if (gx == 0 && gy == 1) {
                appendRef(subs, 4, QStringLiteral("M31_Statue"), 2000.0f, 8200.0f, 128.0f,
                          0.0f, 0.0f, 0.2f);
            } else {
                appendRef(subs, 5, QStringLiteral("M31_Statue"), 8200.0f, 8200.0f, 128.0f,
                          0.0f, 0.0f, 0.3f);
            }
            writeRec(writer, NAME('CELL'), subs);
        }
    }

    // Interior cell with a paired door.
    {
        QVector<Tes3Sub> subs;
        subs.append(subZ(NAME('NAME'), QStringLiteral("M31_Interior")));
        QByteArray cellData(12, '\0');
        wrU32(cellData, 0, 1);
        wrI32(cellData, 4, -1);
        wrI32(cellData, 8, -1);
        subs.append(sub(NAME('DATA'), cellData));
        const float intDoorDodt[6] = {1000.0f, 1000.0f, 128.0f, 0.0f, 0.0f, 0.2f};
        appendRef(subs, 1, QStringLiteral("M31_Door"), 64.0f, 32.0f, 16.0f,
                  0.0f, 0.0f, 0.3f, 1.0f, QString(), QStringLiteral("M31_World_Cell_0_0"), intDoorDodt);
        writeRec(writer, NAME('CELL'), subs);
    }

    // LAND records for the 2x2 source exterior grid.
    for (int gy = 0; gy < 2; ++gy) {
        for (int gx = 0; gx < 2; ++gx) {
            QByteArray intv(8, '\0');
            wrI32(intv, 0, gx);
            wrI32(intv, 4, gy);
            writeRec(writer, NAME('LAND'), {
                sub(NAME('INTV'), intv),
                sub(NAME('VHGT'), buildTes3Vhgt(gx, gy)),
                sub(NAME('VNML'), buildTes3Vnml(gx, gy)),
                sub(NAME('VCLR'), buildTes3Vclr(gx, gy)),
                sub(NAME('VTEX'), buildTes3Vtex(gx, gy)),
            });
        }
    }

    // LAND has no NAME subrecord; give the writer a valid final count.
    writer.close();
    if (!file.commit()) {
        *error = QStringLiteral("cannot commit fixture file: %1").arg(path);
        return false;
    }
    return true;
}

// Minimal recursive TES4 reader for independent output verification.
struct OutSub
{
    QString name;
    QByteArray data;
};

struct OutRec
{
    QString type;
    quint32 formId = 0;
    quint32 flags = 0;
    quint16 formVersion = 0;
    QVector<OutSub> subs;
    quint32 parentCell = 0;
};

struct OutFile
{
    QByteArray bytes;
    QVector<OutRec> records;
};

const OutSub* findSub(const OutRec& rec, const QString& name)
{
    for (const OutSub& s : rec.subs)
        if (s.name == name)
            return &s;
    return nullptr;
}

QVector<const OutSub*> findSubs(const OutRec& rec, const QString& name)
{
    QVector<const OutSub*> out;
    for (const OutSub& s : rec.subs)
        if (s.name == name)
            out.append(&s);
    return out;
}

QString recEditorId(const OutRec& rec)
{
    const OutSub* s = findSub(rec, QStringLiteral("EDID"));
    if (!s)
        return QString();
    QByteArray b = s->data;
    while (b.endsWith('\0'))
        b.chop(1);
    return QString::fromUtf8(b);
}

const OutRec* findOutRec(const OutFile& file, const QString& type, const QString& edid = QString())
{
    for (const OutRec& rec : file.records) {
        if (rec.type != type)
            continue;
        if (edid.isEmpty() || recEditorId(rec) == edid)
            return &rec;
    }
    return nullptr;
}

int countOutRecs(const OutFile& file, const QString& type)
{
    int n = 0;
    for (const OutRec& rec : file.records)
        if (rec.type == type)
            ++n;
    return n;
}

bool parseTes4File(const QString& path, OutFile& out, QString* error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("cannot open output '%1'").arg(path);
        return false;
    }
    out = OutFile{};
    out.bytes = f.readAll();
    if (out.bytes.size() < 24 || std::memcmp(out.bytes.constData(), "TES4", 4) != 0) {
        *error = QStringLiteral("output is not a TES4 plugin");
        return false;
    }
    std::function<bool(int, int, quint32, int)> parseRange;
    parseRange = [&](int start, int end, quint32 parentCell, int depth) -> bool {
        if (depth > 32) {
            *error = QStringLiteral("GRUP nesting too deep");
            return false;
        }
        int pos = start;
        while (pos + 24 <= end) {
            const QString type = QString::fromLatin1(out.bytes.constData() + pos, 4);
            const quint32 size = rdU32(out.bytes, pos + 4);
            if (type == QStringLiteral("GRUP")) {
                // Bethesda GRUP sizes include their full 24-byte header.
                if (size < 24 || pos + static_cast<int>(size) > end) {
                    *error = QStringLiteral("GRUP extends past parent at %1").arg(pos);
                    return false;
                }
                const quint32 label = rdU32(out.bytes, pos + 8);
                const quint32 groupType = rdU32(out.bytes, pos + 12);
                quint32 childParent = parentCell;
                if (groupType == 6 || groupType == 8 || groupType == 9 || groupType == 10)
                    childParent = label;
                else if (groupType == 0)
                    childParent = 0;
                if (!parseRange(pos + 24, pos + static_cast<int>(size), childParent, depth + 1))
                    return false;
                pos += static_cast<int>(size);
                continue;
            }
            if (pos + 24 + static_cast<int>(size) > end) {
                *error = QStringLiteral("record extends past parent at %1 (%2)").arg(pos).arg(type);
                return false;
            }
            {
                OutRec rec;
                rec.type = type;
                rec.flags = rdU32(out.bytes, pos + 8);
                rec.formId = rdU32(out.bytes, pos + 12);
                rec.formVersion = rdU16(out.bytes, pos + 20);
                rec.parentCell = parentCell;
                int p = pos + 24;
                const int payloadEnd = pos + 24 + static_cast<int>(size);
                while (p + 6 <= payloadEnd) {
                    QString name = QString::fromLatin1(out.bytes.constData() + p, 4);
                    quint32 subSize = rdU16(out.bytes, p + 4);
                    p += 6;
                    if (name == QStringLiteral("XXXX") && subSize == 4) {
                        const quint32 realSize = rdU32(out.bytes, p);
                        p += 4;
                        if (p + 6 > payloadEnd) {
                            *error = QStringLiteral("truncated XXXX subrecord");
                            return false;
                        }
                        name = QString::fromLatin1(out.bytes.constData() + p, 4);
                        p += 6;
                        subSize = realSize;
                    }
                    if (p + static_cast<int>(subSize) > payloadEnd) {
                        *error = QStringLiteral("subrecord %1 extends past record %2").arg(name, type);
                        return false;
                    }
                    rec.subs.append(OutSub{ name, out.bytes.mid(p, static_cast<int>(subSize)) });
                    p += static_cast<int>(subSize);
                }
                out.records.append(std::move(rec));
                pos += 24 + static_cast<int>(size);
            }
        }
        if (pos != end) {
            *error = QStringLiteral("trailing bytes in container at %1").arg(pos);
            return false;
        }
        return true;
    };
    if (!parseRange(0, out.bytes.size(), 0, 0))
        return false;
    return true;
}

bool decodeTes5Land(const OutRec& land, float heights[33][33], QByteArray& normals, QByteArray& colors,
                    QVector<int>& btxtQuads, QVector<quint32>& btxtIds)
{
    const OutSub* vhgt = findSub(land, QStringLiteral("VHGT"));
    const OutSub* vnml = findSub(land, QStringLiteral("VNML"));
    const OutSub* vclr = findSub(land, QStringLiteral("VCLR"));
    if (!vhgt || vhgt->data.size() < 4 + 33 * 33 + 3)
        return false;
    if (!vnml || vnml->data.size() < 33 * 33 * 3)
        return false;
    if (!vclr || vclr->data.size() < 33 * 33 * 3)
        return false;
    const float offset = rdF32(vhgt->data, 0);
    if (!std::isfinite(offset))
        return false;
    float row = offset;
    for (int y = 0; y < 33; ++y) {
        row += static_cast<float>(static_cast<qint8>(vhgt->data.at(4 + y * 33)));
        float col = row;
        heights[y][0] = col * 8.0f;
        for (int x = 1; x < 33; ++x) {
            col += static_cast<float>(static_cast<qint8>(vhgt->data.at(4 + y * 33 + x)));
            heights[y][x] = col * 8.0f;
        }
    }
    normals = vnml->data.left(33 * 33 * 3);
    colors = vclr->data.left(33 * 33 * 3);
    btxtQuads.clear();
    btxtIds.clear();
    for (const OutSub* s : findSubs(land, QStringLiteral("BTXT"))) {
        if (s->data.size() < 8)
            return false;
        btxtIds.append(rdU32(s->data, 0));
        btxtQuads.append(static_cast<quint8>(s->data.at(4)));
    }
    return true;
}

bool runEngineHeadless(const QString& pluginPath, QString& output, int& exitCode,
                       const QString& dataDir = QString())
{
    const QString exe = QCoreApplication::applicationDirPath() + QStringLiteral("/openck_engine.exe");
    if (!QFileInfo::exists(exe)) {
        output = QStringLiteral("openck_engine.exe not found at %1").arg(exe);
        exitCode = -1;
        return false;
    }
    QStringList args{QStringLiteral("--headless-load"), pluginPath};
    if (!dataDir.trimmed().isEmpty())
        args << QStringLiteral("--data-dir") << dataDir;
    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exe, args);
    if (!process.waitForStarted(30000)) {
        output = QStringLiteral("failed to start openck_engine: %1").arg(process.errorString());
        exitCode = -1;
        return false;
    }
    if (!process.waitForFinished(180000)) {
        process.kill();
        process.waitForFinished(5000);
        output = QStringLiteral("openck_engine timed out:\n") + QString::fromLocal8Bit(process.readAll());
        exitCode = -1;
        return false;
    }
    exitCode = process.exitCode();
    output = QString::fromLocal8Bit(process.readAll());
    return true;
}

int outputMetricInt(const QString& output, const QString& key)
{
    const int pos = output.indexOf(key);
    if (pos < 0)
        return -1;
    const int start = pos + key.size();
    int end = start;
    while (end < output.size() && output.at(end).isDigit())
        ++end;
    if (end == start)
        return -1;
    return output.mid(start, end - start).toInt();
}

bool nearly(float a, float b, float eps = 1.0e-3f)
{
    return std::fabs(a - b) <= eps;
}

} // namespace

class TestTes3To5Migrator : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void testMigrationAcceptance();
    void testMasterFlagAndRetailGuard();
    void testMeshUpgradeAndEngineLoad();
};

void TestTes3To5Migrator::initTestCase()
{
    OpenCK::Logging::Logger::instance().setMinLevel(OpenCK::Logging::LogLevel::Warning);
}

void TestTes3To5Migrator::testMigrationAcceptance()
{
    const QString srcPath = tempPath(QStringLiteral("test_m31_src.esp"));
    const QString outPath = tempPath(QStringLiteral("test_m31_out.esp"));
    const QString reportPath = tempPath(QStringLiteral("test_m31_report.json"));
    QFile::remove(srcPath);
    QFile::remove(outPath);
    QFile::remove(reportPath);

    QString error;
    QVERIFY2(writeSyntheticTes3Plugin(srcPath, &error), qPrintable(error));

    MigrationReport report;
    QVERIFY2(migrateTes3ToTes5(srcPath, outPath, reportPath, Tes3To5Options(), &report),
             qPrintable(report.error));
    QVERIFY(report.ok);
    QCOMPARE(report.objectsConverted, 15);
    QCOMPARE(report.npcsConverted, 2);
    QCOMPARE(report.exteriorCellsSplit, 4);
    QCOMPARE(report.cellsConverted, 17);
    QCOMPARE(report.landCellsWritten, 16);
    QCOMPARE(report.refsConverted, 6);
    QCOMPARE(report.doorsLinked, 2);
    QCOMPARE(report.aiPackagesConverted, 2);
    QCOMPARE(report.aiPackagesApproximated, 2);
    QCOMPARE(report.questsConverted, 1);
    QCOMPARE(report.dialogsConverted, 2);
    QCOMPARE(report.infosConverted, 2);
    QCOMPARE(report.conditionsConverted, 5);
    QCOMPARE(report.conditionsUnmapped, 1);
    QCOMPARE(report.scriptsConverted, 2);
    QCOMPARE(report.scriptTodoLines, 1);
    QVERIFY(report.approximated >= 16);
    QVERIFY(report.skipped > 0);
    QCOMPARE(report.idMap.value(QStringLiteral("m31_dirt")), 0x00000800u);
    QCOMPARE(report.idMap.value(QStringLiteral("m31_stone")), 0x00000801u);
    QCOMPARE(report.idMap.value(QStringLiteral("m31_statue")), 0x00000802u);
    QCOMPARE(report.idMap.value(QStringLiteral("m31_door")), 0x00000803u);
    QVERIFY(report.idMap.contains(QStringLiteral("m31_chest")));
    QVERIFY(report.idMap.contains(QStringLiteral("m31_guard")));
    QVERIFY(report.idMap.contains(QStringLiteral("m31_world")));
    QVERIFY(report.idMap.contains(QStringLiteral("m31_world_cell_1_1")));

    const QString warnings = report.warnings.join(QLatin1Char('\n'));
    QVERIFY(warnings.contains(QStringLiteral("VTEX->BTXT")));
    QVERIFY(warnings.contains(QStringLiteral("CREA 'M31_Bug': approximated as TES5 NPC_")));
    QVERIFY(warnings.contains(QStringLiteral("WPDT approximated")));
    QVERIFY(warnings.contains(QStringLiteral("unmapped TES3 subrecord")));
    QVERIFY(warnings.contains(QStringLiteral("M31_Guard_Pack1")));
    QVERIFY(warnings.contains(QStringLiteral("M31_Guard_Pack2")));
    QVERIFY(warnings.contains(QStringLiteral("approximated as TES5 PACK")));
    QVERIFY(warnings.contains(QStringLiteral("AI_W")));
    QVERIFY(warnings.contains(QStringLiteral("AI_T")));
    QVERIFY(warnings.contains(QStringLiteral("SCVR NotRace 'M31_Race'")));
    QVERIFY(warnings.contains(QStringLiteral("SCVR '0CsX0M31_Local' (function C) has no TES5 CTDA mapping")));
    QVERIFY(warnings.contains(QStringLiteral("disposition threshold 30 has no TES5 CTDA mapping")));
    QVERIFY(warnings.contains(QStringLiteral("unsupported MWScript line 'Cast")));
    const QString todos = report.todos.join(QLatin1Char('\n'));
    QVERIFY(todos.contains(QStringLiteral("// TODO(migrate): Cast")));
    QVERIFY(todos.contains(QStringLiteral("has no TES5 CTDA mapping")));

    // Clean JSON report.
    {
        QFile rf(reportPath);
        QVERIFY(rf.open(QIODevice::ReadOnly));
        QJsonParseError parseError;
        const QJsonDocument doc = QJsonDocument::fromJson(rf.readAll(), &parseError);
        QVERIFY2(parseError.error == QJsonParseError::NoError, qPrintable(parseError.errorString()));
        QVERIFY(doc.isObject());
        const QJsonObject obj = doc.object();
        QCOMPARE(obj.value(QStringLiteral("ok")).toBool(), true);
        QCOMPARE(obj.value(QStringLiteral("objectsConverted")).toInt(), 15);
        QCOMPARE(obj.value(QStringLiteral("cellsConverted")).toInt(), 17);
        QCOMPARE(obj.value(QStringLiteral("exteriorCellsSplit")).toInt(), 4);
        QCOMPARE(obj.value(QStringLiteral("landCellsWritten")).toInt(), 16);
        QCOMPARE(obj.value(QStringLiteral("refsConverted")).toInt(), 6);
        QCOMPARE(obj.value(QStringLiteral("doorsLinked")).toInt(), 2);
        QCOMPARE(obj.value(QStringLiteral("npcsConverted")).toInt(), 2);
        QCOMPARE(obj.value(QStringLiteral("aiPackagesConverted")).toInt(), 2);
        QCOMPARE(obj.value(QStringLiteral("aiPackagesApproximated")).toInt(), 2);
        QCOMPARE(obj.value(QStringLiteral("questsConverted")).toInt(), 1);
        QCOMPARE(obj.value(QStringLiteral("dialogsConverted")).toInt(), 2);
        QCOMPARE(obj.value(QStringLiteral("infosConverted")).toInt(), 2);
        QCOMPARE(obj.value(QStringLiteral("conditionsConverted")).toInt(), 5);
        QCOMPARE(obj.value(QStringLiteral("conditionsUnmapped")).toInt(), 1);
        QCOMPARE(obj.value(QStringLiteral("scriptsConverted")).toInt(), 2);
        QCOMPARE(obj.value(QStringLiteral("scriptTodoLines")).toInt(), 1);
        QVERIFY(obj.value(QStringLiteral("approximated")).toInt() >= 16);
        QVERIFY(obj.value(QStringLiteral("skipped")).toInt() > 0);
        const QJsonObject ids = obj.value(QStringLiteral("idMap")).toObject();
        QCOMPARE(ids.value(QStringLiteral("m31_dirt")).toString(), QStringLiteral("0x00000800"));
        QVERIFY(ids.size() > 35);
        QVERIFY(obj.value(QStringLiteral("warnings")).toArray().size() > 0);
        QVERIFY(obj.value(QStringLiteral("todos")).toArray().size() > 0);
    }

    OutFile out;
    QVERIFY2(parseTes4File(outPath, out, &error), qPrintable(error));
    const OutRec* hdr = findOutRec(out, QStringLiteral("TES4"));
    QVERIFY(hdr != nullptr);
    QCOMPARE(hdr->formVersion, static_cast<quint16>(44));
    QCOMPARE(hdr->flags & 0x1u, 0u);
    const OutSub* hedr = findSub(*hdr, QStringLiteral("HEDR"));
    QVERIFY(hedr != nullptr);
    QVERIFY(hedr->data.size() >= 4);
    QVERIFY(nearly(rdF32(hedr->data, 0), 1.70f));

    // Record counts by type.
    QCOMPARE(countOutRecs(out, QStringLiteral("LTEX")), 2);
    QCOMPARE(countOutRecs(out, QStringLiteral("TXST")), 2);
    QCOMPARE(countOutRecs(out, QStringLiteral("STAT")), 1);
    QCOMPARE(countOutRecs(out, QStringLiteral("DOOR")), 1);
    QCOMPARE(countOutRecs(out, QStringLiteral("CONT")), 1);
    QCOMPARE(countOutRecs(out, QStringLiteral("WEAP")), 1);
    QCOMPARE(countOutRecs(out, QStringLiteral("ARMO")), 1);
    QCOMPARE(countOutRecs(out, QStringLiteral("CLOT")), 1);
    QCOMPARE(countOutRecs(out, QStringLiteral("ALCH")), 1);
    QCOMPARE(countOutRecs(out, QStringLiteral("INGR")), 1);
    QCOMPARE(countOutRecs(out, QStringLiteral("MISC")), 1);
    QCOMPARE(countOutRecs(out, QStringLiteral("BOOK")), 1);
    QCOMPARE(countOutRecs(out, QStringLiteral("LIGH")), 1);
    QCOMPARE(countOutRecs(out, QStringLiteral("NPC_")), 2);
    QCOMPARE(countOutRecs(out, QStringLiteral("WRLD")), 1);
    QCOMPARE(countOutRecs(out, QStringLiteral("CELL")), 17);
    QCOMPARE(countOutRecs(out, QStringLiteral("LAND")), 16);
    QCOMPARE(countOutRecs(out, QStringLiteral("REFR")), 6);
    QCOMPARE(countOutRecs(out, QStringLiteral("PACK")), 2);
    QCOMPARE(countOutRecs(out, QStringLiteral("QUST")), 1);
    QCOMPARE(countOutRecs(out, QStringLiteral("DIAL")), 2);
    QCOMPARE(countOutRecs(out, QStringLiteral("INFO")), 2);

    QCOMPARE(recEditorId(*findOutRec(out, QStringLiteral("LTEX"), QStringLiteral("M31_Dirt"))),
             QStringLiteral("M31_Dirt"));
    QCOMPARE(recEditorId(*findOutRec(out, QStringLiteral("LTEX"), QStringLiteral("M31_Stone"))),
             QStringLiteral("M31_Stone"));

    // LTEX TNAM -> TXST TX00 diffuse texture links for terrain rendering.
    {
        const struct LtexLinkCheck
        {
            const char *ltexId;
            const char *texturePath;
        } checks[] = {
            {"M31_Dirt", "textures/m31/dirt.dds"},
            {"M31_Stone", "textures/m31/stone.dds"},
        };
        for (const LtexLinkCheck& check : checks) {
            const OutRec* ltex = findOutRec(out, QStringLiteral("LTEX"), QString::fromLatin1(check.ltexId));
            QVERIFY(ltex != nullptr);
            const OutSub* tnam = findSub(*ltex, QStringLiteral("TNAM"));
            QVERIFY(tnam != nullptr && tnam->data.size() == 4);
            const quint32 txstFormId = rdU32(tnam->data, 0);
            QVERIFY(txstFormId != 0);
            const OutRec* txst = nullptr;
            for (const OutRec& rec : out.records) {
                if (rec.type == QStringLiteral("TXST") && rec.formId == txstFormId) {
                    txst = &rec;
                    break;
                }
            }
            QVERIFY(txst != nullptr);
            QCOMPARE(recEditorId(*txst), QString::fromLatin1(check.ltexId) + QStringLiteral("_TXST"));
            const OutSub* tx00 = findSub(*txst, QStringLiteral("TX00"));
            QVERIFY(tx00 != nullptr);
            QByteArray path = tx00->data;
            while (path.endsWith('\0'))
                path.chop(1);
            QCOMPARE(QString::fromLatin1(path), QString::fromLatin1(check.texturePath));
        }
    }

    // WEAP WPDT -> DATA/DNAM
    {
        const OutRec* weap = findOutRec(out, QStringLiteral("WEAP"), QStringLiteral("M31_Sword"));
        QVERIFY(weap != nullptr);
        const OutSub* data = findSub(*weap, QStringLiteral("DATA"));
        const OutSub* dnam = findSub(*weap, QStringLiteral("DNAM"));
        QVERIFY(data != nullptr && data->data.size() == 10);
        QCOMPARE(rdU32(data->data, 0), 120u);
        QVERIFY(nearly(rdF32(data->data, 4), 8.0f));
        QCOMPARE(rdU16(data->data, 8), static_cast<quint16>(15));
        QVERIFY(dnam != nullptr && dnam->data.size() == 100);
        QVERIFY(nearly(rdF32(dnam->data, 4), 1.25f));
        QVERIFY(nearly(rdF32(dnam->data, 8), 1.05f));
        QVERIFY(findSub(*weap, QStringLiteral("MODL")) != nullptr);
        QVERIFY(findSub(*weap, QStringLiteral("ICON")) != nullptr);
    }

    // ARMO AODT -> DATA/DNAM
    {
        const OutRec* armo = findOutRec(out, QStringLiteral("ARMO"), QStringLiteral("M31_Shield"));
        QVERIFY(armo != nullptr);
        const OutSub* data = findSub(*armo, QStringLiteral("DATA"));
        const OutSub* dnam = findSub(*armo, QStringLiteral("DNAM"));
        const OutSub* mod2 = findSub(*armo, QStringLiteral("MOD2"));
        QVERIFY(data != nullptr && data->data.size() == 8);
        QCOMPARE(rdU32(data->data, 0), 200u);
        QVERIFY(nearly(rdF32(data->data, 4), 12.0f));
        QVERIFY(dnam != nullptr && dnam->data.size() == 4);
        QCOMPARE(rdU32(dnam->data, 0), 45u);
        QVERIFY(mod2 != nullptr);
        QCOMPARE(QString::fromUtf8(mod2->data.constData()), QStringLiteral("meshes\\m31\\shield.nif"));
    }

    // CONT NPCO -> CNTO
    {
        const OutRec* cont = findOutRec(out, QStringLiteral("CONT"), QStringLiteral("M31_Chest"));
        QVERIFY(cont != nullptr);
        const OutSub* data = findSub(*cont, QStringLiteral("DATA"));
        QVERIFY(data != nullptr && data->data.size() == 8);
        QVERIFY(nearly(rdF32(data->data, 0), 50.0f));
        const OutSub* cnto = findSub(*cont, QStringLiteral("CNTO"));
        QVERIFY(cnto != nullptr && cnto->data.size() == 8);
        QCOMPARE(rdU32(cnto->data, 0), report.idMap.value(QStringLiteral("m31_statue")));
        QCOMPARE(rdI32(cnto->data, 4), 2);
        const OutSub* full = findSub(*cont, QStringLiteral("FULL"));
        QVERIFY(full != nullptr && QByteArray(full->data.constData()).trimmed() == "M31 Chest");
    }

    // NPC_ stats/items and CREA -> NPC_.
    {
        const OutRec* guard = findOutRec(out, QStringLiteral("NPC_"), QStringLiteral("M31_Guard"));
        QVERIFY(guard != nullptr);
        const OutSub* acbs = findSub(*guard, QStringLiteral("ACBS"));
        QVERIFY(acbs != nullptr && acbs->data.size() == 24);
        QCOMPARE(rdU32(acbs->data, 0), 0x10u);
        QCOMPARE(rdI32(acbs->data, 8), 5);
        const OutSub* cnto = findSub(*guard, QStringLiteral("CNTO"));
        QVERIFY(cnto != nullptr && cnto->data.size() == 8);
        QCOMPARE(rdU32(cnto->data, 0), report.idMap.value(QStringLiteral("m31_sword")));
        QCOMPARE(rdI32(cnto->data, 4), 1);
        QVERIFY(findSub(*guard, QStringLiteral("FULL")) != nullptr);
        QVERIFY(findSub(*guard, QStringLiteral("MODL")) != nullptr);
        const OutRec* bug = findOutRec(out, QStringLiteral("NPC_"), QStringLiteral("M31_Bug"));
        QVERIFY(bug != nullptr);
        QVERIFY(findSub(*bug, QStringLiteral("ACBS")) != nullptr);
        const OutSub* bugCnto = findSub(*bug, QStringLiteral("CNTO"));
        QVERIFY(bugCnto != nullptr && bugCnto->data.size() == 8);
        QCOMPARE(rdU32(bugCnto->data, 0), report.idMap.value(QStringLiteral("m31_mug")));
    }

    // Remaining mapped item/light records.
    {
        const OutRec* alch = findOutRec(out, QStringLiteral("ALCH"), QStringLiteral("M31_Potion"));
        QVERIFY(alch != nullptr);
        const OutSub* alchData = findSub(*alch, QStringLiteral("DATA"));
        QVERIFY(alchData != nullptr && alchData->data.size() == 8);
        QVERIFY(nearly(rdF32(alchData->data, 0), 0.5f));
        QCOMPARE(rdU32(alchData->data, 4), 40u);
        QVERIFY(findSub(*alch, QStringLiteral("FULL")) != nullptr);

        const OutRec* ingr = findOutRec(out, QStringLiteral("INGR"), QStringLiteral("M31_Herb"));
        QVERIFY(ingr != nullptr && findSub(*ingr, QStringLiteral("DATA")) != nullptr);

        const OutRec* misc = findOutRec(out, QStringLiteral("MISC"), QStringLiteral("M31_Mug"));
        QVERIFY(misc != nullptr);
        const OutSub* miscData = findSub(*misc, QStringLiteral("DATA"));
        QVERIFY(miscData != nullptr && miscData->data.size() == 8);
        QCOMPARE(rdU32(miscData->data, 0), 3u);
        QVERIFY(nearly(rdF32(miscData->data, 4), 0.4f));

        const OutRec* book = findOutRec(out, QStringLiteral("BOOK"), QStringLiteral("M31_Tome"));
        QVERIFY(book != nullptr);
        const OutSub* bookData = findSub(*book, QStringLiteral("DATA"));
        QVERIFY(bookData != nullptr && bookData->data.size() == 8);
        QCOMPARE(rdU32(bookData->data, 0), 50u);
        QVERIFY(nearly(rdF32(bookData->data, 4), 2.0f));
        const OutSub* desc = findSub(*book, QStringLiteral("DESC"));
        QVERIFY(desc != nullptr && QByteArray(desc->data.constData()).trimmed() == "M31 book text");

        const OutRec* ligh = findOutRec(out, QStringLiteral("LIGH"), QStringLiteral("M31_Lamp"));
        QVERIFY(ligh != nullptr);
        const OutSub* lighData = findSub(*ligh, QStringLiteral("DATA"));
        QVERIFY(lighData != nullptr && lighData->data.size() == 32);
        QCOMPARE(rdI32(lighData->data, 0), -1);
        QCOMPARE(rdU32(lighData->data, 4), 128u);
        QCOMPARE(rdU32(lighData->data, 8), 0x00ffaau);

        QVERIFY(findOutRec(out, QStringLiteral("CLOT"), QStringLiteral("M31_Robe")) != nullptr);
        QVERIFY(findOutRec(out, QStringLiteral("DOOR"), QStringLiteral("M31_Door")) != nullptr);
        QVERIFY(findOutRec(out, QStringLiteral("STAT"), QStringLiteral("M31_Statue")) != nullptr);
    }

    // WRLD owns split cells + water height.
    {
        const OutRec* wrld = findOutRec(out, QStringLiteral("WRLD"), QStringLiteral("M31_World"));
        QVERIFY(wrld != nullptr);
        QCOMPARE(recEditorId(*wrld), QStringLiteral("M31_World"));
        const OutSub* dnam = findSub(*wrld, QStringLiteral("DNAM"));
        QVERIFY(dnam != nullptr && dnam->data.size() == 8);
        QVERIFY(nearly(rdF32(dnam->data, 4), kWaterHeight));
    }

    // Exterior cells: 4x4 split grid, XCLW water, interior 1:1.
    QHash<quint32, QPair<int, int>> cellGridByFormId;
    QHash<quint32, QString> cellEditorByFormId;
    for (const OutRec& rec : out.records) {
        if (rec.type != QStringLiteral("CELL"))
            continue;
        const QString edid = recEditorId(rec);
        cellEditorByFormId.insert(rec.formId, edid);
        const OutSub* xclc = findSub(rec, QStringLiteral("XCLC"));
        if (xclc) {
            QCOMPARE(xclc->data.size(), 8);
            cellGridByFormId.insert(rec.formId, {rdI32(xclc->data, 0), rdI32(xclc->data, 4)});
            const OutSub* xclw = findSub(rec, QStringLiteral("XCLW"));
            QVERIFY(xclw != nullptr && xclw->data.size() == 4);
            QVERIFY(nearly(rdF32(xclw->data, 0), kWaterHeight));
            const OutSub* data = findSub(rec, QStringLiteral("DATA"));
            QVERIFY(data != nullptr && data->data.size() == 1 && static_cast<quint8>(data->data.at(0)) == 0);
        } else {
            QCOMPARE(edid, QStringLiteral("M31_Interior"));
            const OutSub* data = findSub(rec, QStringLiteral("DATA"));
            QVERIFY(data != nullptr && data->data.size() == 1 && static_cast<quint8>(data->data.at(0)) == 1);
        }
    }
    for (int gy = 0; gy < 4; ++gy)
        for (int gx = 0; gx < 4; ++gx)
            QVERIFY(findOutRec(out, QStringLiteral("CELL"),
                               QStringLiteral("M31_World_Cell_%1_%2").arg(gx).arg(gy)) != nullptr);

    // LAND: exact quadrant height/normal/color, exact seams, 4 BTXT quadrants.
    struct LandCheck
    {
        float h[33][33];
        QByteArray normals;
        QByteArray colors;
    };
    QHash<quint64, LandCheck> landByGrid;
    const quint32 dirtFid = report.idMap.value(QStringLiteral("m31_dirt"));
    const quint32 stoneFid = report.idMap.value(QStringLiteral("m31_stone"));
    bool sawDirtBtxt = false;
    bool sawStoneBtxt = false;
    for (const OutRec& rec : out.records) {
        if (rec.type != QStringLiteral("LAND"))
            continue;
        const auto cellIt = cellGridByFormId.constFind(rec.parentCell);
        QVERIFY2(cellIt != cellGridByFormId.constEnd(), "LAND is not inside an exterior cell children group");
        const int tgx = cellIt.value().first;
        const int tgy = cellIt.value().second;
        LandCheck check;
        QVector<int> quads;
        QVector<quint32> ids;
        QByteArray vnml, vclr;
        QVERIFY(decodeTes5Land(rec, check.h, vnml, vclr, quads, ids));
        check.normals = vnml;
        check.colors = vclr;
        QCOMPARE(quads.size(), 4);
        QCOMPARE(ids.size(), 4);
        for (int bq = 0; bq < 4; ++bq) {
            QCOMPARE(quads[bq], bq);
            QVERIFY(ids[bq] == dirtFid || ids[bq] == stoneFid);
            if (ids[bq] == dirtFid)
                sawDirtBtxt = true;
            if (ids[bq] == stoneFid)
                sawStoneBtxt = true;
        }
        const int srcGx = tgx / 2;
        const int srcGy = tgy / 2;
        const int qx = tgx % 2;
        const int qy = tgy % 2;
        for (int y = 0; y < 33; ++y) {
            for (int x = 0; x < 33; ++x) {
                const int vx = srcGx * 64 + qx * 32 + x;
                const int vy = srcGy * 64 + qy * 32 + y;
                const float expectedH = fixtureHeight(vx, vy);
                QVERIFY2(check.h[y][x] == expectedH,
                         qPrintable(QStringLiteral("height mismatch at grid (%1,%2) local (%3,%4): %5 vs %6")
                                        .arg(tgx).arg(tgy).arg(x).arg(y).arg(check.h[y][x]).arg(expectedH)));
                const QByteArray n = fixtureNormal(vx, vy);
                const QByteArray c = fixtureColor(vx, vy);
                const int off = (y * 33 + x) * 3;
                QVERIFY(check.normals.at(off) == n[0] && check.normals.at(off + 1) == n[1] &&
                        check.normals.at(off + 2) == n[2]);
                QVERIFY(check.colors.at(off) == c[0] && check.colors.at(off + 1) == c[1] &&
                        check.colors.at(off + 2) == c[2]);
            }
        }
        landByGrid.insert((static_cast<quint64>(static_cast<quint32>(tgx)) << 32) | static_cast<quint32>(tgy),
                          check);
    }
    QCOMPARE(landByGrid.size(), 16);
    QVERIFY(sawDirtBtxt && sawStoneBtxt);
    auto landGrid = [&](int gx, int gy) -> const LandCheck& {
        return landByGrid[(static_cast<quint64>(static_cast<quint32>(gx)) << 32) | static_cast<quint32>(gy)];
    };
    // Exact shared edges across every neighbour pair (including cross-source seams).
    for (int gy = 0; gy < 4; ++gy) {
        for (int gx = 0; gx < 4; ++gx) {
            const LandCheck& center = landGrid(gx, gy);
            if (gx + 1 < 4) {
                const LandCheck& right = landGrid(gx + 1, gy);
                for (int y = 0; y < 33; ++y) {
                    QCOMPARE(center.h[y][32], right.h[y][0]);
                    for (int k = 0; k < 3; ++k) {
                        QCOMPARE(center.normals.at((y * 33 + 32) * 3 + k),
                                 right.normals.at((y * 33 + 0) * 3 + k));
                        QCOMPARE(center.colors.at((y * 33 + 32) * 3 + k),
                                 right.colors.at((y * 33 + 0) * 3 + k));
                    }
                }
            }
            if (gy + 1 < 4) {
                const LandCheck& below = landGrid(gx, gy + 1);
                for (int x = 0; x < 33; ++x) {
                    QCOMPARE(center.h[32][x], below.h[0][x]);
                    for (int k = 0; k < 3; ++k) {
                        QCOMPARE(center.normals.at((32 * 33 + x) * 3 + k),
                                 below.normals.at((0 * 33 + x) * 3 + k));
                        QCOMPARE(center.colors.at((32 * 33 + x) * 3 + k),
                                 below.colors.at((0 * 33 + x) * 3 + k));
                    }
                }
            }
        }
    }

    // REFR: world transform/owner/scale in split cell floor(x/4096),floor(y/4096), XTEL links.
    {
        const quint32 statueFid = report.idMap.value(QStringLiteral("m31_statue"));
        const quint32 guardFid = report.idMap.value(QStringLiteral("m31_guard"));
        const quint32 doorFid = report.idMap.value(QStringLiteral("m31_door"));
        const OutRec* ownerRef = nullptr;
        QVector<const OutRec*> doorRefs;
        for (const OutRec& rec : out.records) {
            if (rec.type != QStringLiteral("REFR"))
                continue;
            const OutSub* name = findSub(rec, QStringLiteral("NAME"));
            QVERIFY(name != nullptr && name->data.size() == 4);
            const quint32 baseId = rdU32(name->data, 0);
            if (baseId == statueFid) {
                const OutSub* data = findSub(rec, QStringLiteral("DATA"));
                QVERIFY(data != nullptr && data->data.size() == 24);
                if (nearly(rdF32(data->data, 0), 4500.0f)) {
                    ownerRef = &rec;
                    const auto gridIt = cellGridByFormId.constFind(rec.parentCell);
                    QVERIFY(gridIt != cellGridByFormId.constEnd());
                    QCOMPARE(gridIt.value().first, 1);
                    QCOMPARE(gridIt.value().second, 1);
                    QVERIFY(nearly(rdF32(data->data, 4), 4500.0f));
                    QVERIFY(nearly(rdF32(data->data, 8), 128.0f));
                    QVERIFY(nearly(rdF32(data->data, 20), 0.5f));
                    const OutSub* xscl = findSub(rec, QStringLiteral("XSCL"));
                    QVERIFY(xscl != nullptr && xscl->data.size() == 4);
                    QVERIFY(nearly(rdF32(xscl->data, 0), 1.5f));
                    const OutSub* xown = findSub(rec, QStringLiteral("XOWN"));
                    QVERIFY(xown != nullptr && xown->data.size() == 4);
                    QCOMPARE(rdU32(xown->data, 0), guardFid);
                    QVERIFY(findSub(rec, QStringLiteral("XTEL")) == nullptr);
                }
            } else if (baseId == doorFid) {
                doorRefs.append(&rec);
            }
        }
        QVERIFY(ownerRef != nullptr);
        QCOMPARE(doorRefs.size(), 2);
        const OutRec* extDoor = nullptr;
        const OutRec* intDoor = nullptr;
        for (const OutRec* ref : doorRefs) {
            if (cellGridByFormId.contains(ref->parentCell))
                extDoor = ref;
            else if (cellEditorByFormId.value(ref->parentCell) == QStringLiteral("M31_Interior"))
                intDoor = ref;
        }
        QVERIFY(extDoor != nullptr && intDoor != nullptr);
        const OutSub* extXtel = findSub(*extDoor, QStringLiteral("XTEL"));
        const OutSub* intXtel = findSub(*intDoor, QStringLiteral("XTEL"));
        QVERIFY(extXtel != nullptr && extXtel->data.size() == 32);
        QVERIFY(intXtel != nullptr && intXtel->data.size() == 32);
        QCOMPARE(rdU32(extXtel->data, 0), intDoor->formId);
        QVERIFY(nearly(rdF32(extXtel->data, 4), 64.0f));
        QVERIFY(nearly(rdF32(extXtel->data, 8), 32.0f));
        QVERIFY(nearly(rdF32(extXtel->data, 12), 16.0f));
        QVERIFY(nearly(rdF32(extXtel->data, 24), 0.3f));
        QCOMPARE(rdU32(extXtel->data, 28), 0u);
        QCOMPARE(rdU32(intXtel->data, 0), extDoor->formId);
        QVERIFY(nearly(rdF32(intXtel->data, 4), 1000.0f));
        QVERIFY(nearly(rdF32(intXtel->data, 8), 1000.0f));
        QVERIFY(nearly(rdF32(intXtel->data, 12), 128.0f));
        QVERIFY(nearly(rdF32(intXtel->data, 24), 0.2f));
        QCOMPARE(rdU32(intXtel->data, 28), 0u);
    }

    // M32: PACK/PKID, QUST stages, DIAL/INFO response + CTDA conditions, .psc sources.
    {
        auto decodeZ = [](const QByteArray& b) {
            const int nul = b.indexOf('\0');
            return QString::fromUtf8(b.constData(), nul < 0 ? b.size() : nul);
        };
        auto ctdaComparison = [](const OutSub* s) {
            return static_cast<quint8>((static_cast<quint8>(s->data.at(0)) >> 5) & 7u);
        };

        const OutRec* guard = findOutRec(out, QStringLiteral("NPC_"), QStringLiteral("M31_Guard"));
        QVERIFY(guard != nullptr);
        const QVector<const OutSub*> pkids = findSubs(*guard, QStringLiteral("PKID"));
        QCOMPARE(pkids.size(), 2);
        QVector<quint32> pkidIds;
        for (const OutSub* pkid : pkids) {
            QVERIFY(pkid->data.size() == 4);
            pkidIds.append(rdU32(pkid->data, 0));
        }
        QVector<const OutRec*> packs;
        for (const OutRec& rec : out.records)
            if (rec.type == QStringLiteral("PACK"))
                packs.append(&rec);
        QCOMPARE(packs.size(), 2);
        QCOMPARE(packs[0]->formId, pkidIds[0]);
        QCOMPARE(packs[1]->formId, pkidIds[1]);
        QVERIFY(!recEditorId(*packs[0]).isEmpty());
        QVERIFY(recEditorId(*packs[0]).contains(QStringLiteral("M31_Guard_Pack")));
        QVERIFY(recEditorId(*packs[1]).contains(QStringLiteral("M31_Guard_Pack")));
        for (int i = 0; i < 2; ++i) {
            const OutSub* pkdt = findSub(*packs[i], QStringLiteral("PKDT"));
            const OutSub* psdt = findSub(*packs[i], QStringLiteral("PSDT"));
            const OutSub* pldt = findSub(*packs[i], QStringLiteral("PLDT"));
            QVERIFY(pkdt != nullptr && pkdt->data.size() >= 12);
            QVERIFY(psdt != nullptr && psdt->data.size() >= 12);
            QVERIFY(pldt != nullptr && pldt->data.size() >= 12);
            QCOMPARE(rdU32(pkdt->data, 0), 0u);
            QCOMPARE(static_cast<quint8>(pkdt->data.at(4)), i == 0 ? quint8(18) : quint8(7));
            if (i == 0) {
                QCOMPARE(rdI32(pldt->data, 0), 2);
                QCOMPARE(rdI32(pldt->data, 8), 256);
            } else {
                // AI_T CNDT cell resolved to PLDT type 1 (cell).
                QCOMPARE(rdI32(pldt->data, 0), 1);
                QVERIFY(rdU32(pldt->data, 4) != 0);
            }
        }

        const OutRec* quest = findOutRec(out, QStringLiteral("QUST"), QStringLiteral("M31_JournalQuest"));
        QVERIFY(quest != nullptr);
        const QVector<const OutSub*> indx = findSubs(*quest, QStringLiteral("INDX"));
        QCOMPARE(indx.size(), 2);
        QCOMPARE(rdU32(indx[0]->data, 0), 10u);
        QCOMPARE(rdU32(indx[1]->data, 0), 20u);
        const QVector<const OutSub*> stageCnam = findSubs(*quest, QStringLiteral("CNAM"));
        QCOMPARE(stageCnam.size(), 2);
        QCOMPARE(decodeZ(stageCnam[0]->data), QStringLiteral("Stage ten log"));
        QCOMPARE(decodeZ(stageCnam[1]->data), QStringLiteral("Stage twenty log"));

        const OutRec* greeting = findOutRec(out, QStringLiteral("DIAL"), QStringLiteral("M31_Greeting"));
        const OutRec* topic = findOutRec(out, QStringLiteral("DIAL"), QStringLiteral("M31_Topic"));
        QVERIFY(greeting != nullptr && topic != nullptr);
        const OutSub* greetingInam = findSub(*greeting, QStringLiteral("INAM"));
        const OutSub* topicInam = findSub(*topic, QStringLiteral("INAM"));
        QVERIFY(greetingInam != nullptr && greetingInam->data.size() >= 4);
        QVERIFY(topicInam != nullptr && topicInam->data.size() >= 4);
        const quint32 greetingInfoId = rdU32(greetingInam->data, 0);
        const quint32 topicInfoId = rdU32(topicInam->data, 0);
        const OutRec* greetingInfo = nullptr;
        const OutRec* topicInfo = nullptr;
        for (const OutRec& rec : out.records) {
            if (rec.type != QStringLiteral("INFO"))
                continue;
            if (rec.formId == greetingInfoId)
                greetingInfo = &rec;
            else if (rec.formId == topicInfoId)
                topicInfo = &rec;
        }
        QVERIFY(greetingInfo != nullptr && topicInfo != nullptr);

        const OutSub* gCnam = findSub(*greetingInfo, QStringLiteral("CNAM"));
        const OutSub* gNam1 = findSub(*greetingInfo, QStringLiteral("NAM1"));
        const OutSub* gAnam = findSub(*greetingInfo, QStringLiteral("ANAM"));
        QVERIFY(gCnam != nullptr && decodeZ(gCnam->data) == QStringLiteral("Greetings, traveler."));
        QVERIFY(gNam1 != nullptr && decodeZ(gNam1->data) == QStringLiteral("Greetings, traveler."));
        QVERIFY(gAnam != nullptr && gAnam->data.size() == 4);
        QCOMPARE(rdU32(gAnam->data, 0), report.idMap.value(QStringLiteral("m31_guard")));

        const QVector<const OutSub*> gCtda = findSubs(*greetingInfo, QStringLiteral("CTDA"));
        QCOMPARE(gCtda.size(), 4);
        bool sawStage = false, sawItem = false, sawRace = false, sawSex = false;
        const quint32 swordFid = report.idMap.value(QStringLiteral("m31_sword"));
        for (const OutSub* ctda : gCtda) {
            QCOMPARE(ctda->data.size(), 32);
            const quint16 functionId = rdU16(ctda->data, 8);
            if (functionId == 58) {
                sawStage = true;
                QCOMPARE(rdU32(ctda->data, 12), quest->formId);
                QCOMPARE(ctdaComparison(ctda), static_cast<quint8>(3));
                QVERIFY(nearly(rdF32(ctda->data, 4), 10.0f));
            } else if (functionId == 47) {
                sawItem = true;
                QCOMPARE(rdU32(ctda->data, 12), swordFid);
                QCOMPARE(ctdaComparison(ctda), static_cast<quint8>(0));
                QVERIFY(nearly(rdF32(ctda->data, 4), 1.0f));
            } else if (functionId == 69) {
                sawRace = true;
                QCOMPARE(ctdaComparison(ctda), static_cast<quint8>(1));
                QVERIFY(nearly(rdF32(ctda->data, 4), 1.0f));
            } else if (functionId == 70) {
                sawSex = true;
                QCOMPARE(rdU32(ctda->data, 12), 0u);
                QCOMPARE(ctdaComparison(ctda), static_cast<quint8>(0));
            } else {
                QFAIL(qPrintable(QStringLiteral("unexpected greeting CTDA function %1").arg(functionId)));
            }
        }
        QVERIFY(sawStage && sawItem && sawRace && sawSex);

        const OutSub* tCnam = findSub(*topicInfo, QStringLiteral("CNAM"));
        const OutSub* tNam1 = findSub(*topicInfo, QStringLiteral("NAM1"));
        QVERIFY(tCnam != nullptr && decodeZ(tCnam->data) == QStringLiteral("Topic response"));
        QVERIFY(tNam1 != nullptr && decodeZ(tNam1->data) == QStringLiteral("Topic response"));
        const QVector<const OutSub*> tCtda = findSubs(*topicInfo, QStringLiteral("CTDA"));
        QCOMPARE(tCtda.size(), 1);
        QCOMPARE(rdU16(tCtda[0]->data, 8), static_cast<quint16>(47));
        QCOMPARE(rdU32(tCtda[0]->data, 12), swordFid);

        const QString scriptRoot = QDir(QFileInfo(outPath).absolutePath()).filePath(QStringLiteral("Scripts/Source"));
        QVERIFY(QDir(scriptRoot).exists());
        const QString scriptPath = QDir(scriptRoot).filePath(QStringLiteral("M31_Script.psc"));
        QVERIFY2(QFileInfo::exists(scriptPath), qPrintable(scriptPath));
        QFile scriptFile(scriptPath);
        QVERIFY(scriptFile.open(QIODevice::ReadOnly));
        const QString psc = QString::fromUtf8(scriptFile.readAll());
        QVERIFY(psc.contains(QStringLiteral("Event OnInit()")));
        QVERIFY(psc.contains(QStringLiteral("EndEvent")));
        QVERIFY(psc.contains(QStringLiteral("Int doOnce")));
        QVERIFY(psc.contains(QStringLiteral("M31_JournalQuest.GetStage()")));
        QVERIFY(psc.contains(QStringLiteral("M31_JournalQuest.SetStage(20)")));
        QVERIFY(psc.contains(QStringLiteral("Game.GetPlayer().AddItem(\"M31_Sword\", 1)")));
        QVERIFY(psc.contains(QStringLiteral("Game.GetPlayer().RemoveItem(\"M31_Sword\", 1)")));
        QVERIFY(psc.contains(QStringLiteral("Game.GetPlayer().GetItemCount(\"M31_Sword\")")));
        QVERIFY(psc.contains(QStringLiteral("Debug.Notification(\"Quest stage ten\")")));
        QVERIFY(psc.contains(QStringLiteral("elseif (")));
        QVERIFY(psc.contains(QStringLiteral("else")));
        QVERIFY(psc.contains(QStringLiteral("endif")));
        QVERIFY(psc.contains(QStringLiteral("// TODO(migrate): Cast \"M31_Spell\" M31_Guard")));

        const QString fragmentPath = QDir(scriptRoot).filePath(QStringLiteral("TIF__M31_Greeting_Info1.psc"));
        QVERIFY2(QFileInfo::exists(fragmentPath), qPrintable(fragmentPath));
        QFile fragmentFile(fragmentPath);
        QVERIFY(fragmentFile.open(QIODevice::ReadOnly));
        const QString fragmentPsc = QString::fromUtf8(fragmentFile.readAll());
        QVERIFY(fragmentPsc.contains(QStringLiteral("ScriptName TIF__M31_Greeting_Info1")));
        QVERIFY(fragmentPsc.contains(QStringLiteral("M31_JournalQuest.SetStage(10)")));
        QVERIFY(fragmentPsc.contains(QStringLiteral("EndFunction")));
    }

    // Engine headless load: direct plugin start cell is split cell (1,1),
    // whose 3x3 neighbourhood contains 9 terrain cells.
    QString engineOutput;
    int engineExit = -1;
    QVERIFY2(runEngineHeadless(outPath, engineOutput, engineExit), qPrintable(engineOutput));
    if (engineExit != 0 || !engineOutput.contains(QStringLiteral("terrain_cells=9")) ||
        !engineOutput.contains(QStringLiteral("grounded=1")) ||
        !engineOutput.contains(QStringLiteral("fatal_errors=0")) ||
        !engineOutput.contains(QStringLiteral("leaked=0"))) {
        qWarning().noquote() << "openck_engine M31 output:\n" << engineOutput;
    }
    QCOMPARE(engineExit, 0);
    QVERIFY(engineOutput.contains(QStringLiteral("terrain_cells=9")));
    QVERIFY(engineOutput.contains(QStringLiteral("grounded=1")));
    QVERIFY(engineOutput.contains(QStringLiteral("fatal_errors=0")));
    QVERIFY(engineOutput.contains(QStringLiteral("leaked=0")));
    QVERIFY2(outputMetricInt(engineOutput, QStringLiteral("textured_terrain_shapes=")) > 0,
             qPrintable(engineOutput));

    // Leave test_m31_out.esp and test_m31_report.json in %TEMP% for the
    // acceptance openck_engine.exe --headless-load inspection command.
    QFile::remove(srcPath);
}

void TestTes3To5Migrator::testMasterFlagAndRetailGuard()
{
    const QString srcPath = tempPath(QStringLiteral("test_m31_guard_src.esp"));
    QFile::remove(srcPath);
    QString error;
    QVERIFY2(writeSyntheticTes3Plugin(srcPath, &error), qPrintable(error));

    // Optional FileFlag::Master on a .esp output.
    const QString masterOut = tempPath(QStringLiteral("test_m31_master.esp"));
    const QString masterReport = tempPath(QStringLiteral("test_m31_master_report.json"));
    QFile::remove(masterOut);
    QFile::remove(masterReport);
    Tes3To5Options options;
    options.master = true;
    MigrationReport report;
    QVERIFY2(migrateTes3ToTes5(srcPath, masterOut, masterReport, options, &report),
             qPrintable(report.error));
    OutFile masterFile;
    QVERIFY2(parseTes4File(masterOut, masterFile, &error), qPrintable(error));
    const OutRec* hdr = findOutRec(masterFile, QStringLiteral("TES4"));
    QVERIFY(hdr != nullptr);
    QVERIFY((hdr->flags & 0x1u) != 0);
    QFile::remove(masterOut);
    QFile::remove(masterReport);

    // Reserved retail master filename is refused without creating output.
    const QString retailIn = tempPath(QStringLiteral("Morrowind.esm"));
    const QString retailOut = tempPath(QStringLiteral("test_m31_should_not_exist.esp"));
    const QString retailReport = tempPath(QStringLiteral("test_m31_retail_report.json"));
    QFile::remove(retailIn);
    QFile::remove(retailOut);
    QVERIFY(QFile::copy(srcPath, retailIn));
    MigrationReport refused;
    QVERIFY(!migrateTes3ToTes5(retailIn, retailOut, retailReport, Tes3To5Options(), &refused));
    QVERIFY(!refused.ok);
    QVERIFY(refused.error.contains(QStringLiteral("reserved retail master"), Qt::CaseInsensitive));
    QVERIFY(!QFileInfo::exists(retailOut));
    QVERIFY(QFileInfo::exists(retailReport));
    QFile::remove(retailIn);
    QFile::remove(retailReport);

    // Reserved retail master dependency (header MAST) is refused too.
    const QString depIn = tempPath(QStringLiteral("test_m31_dep_master.esp"));
    const QString depOut = tempPath(QStringLiteral("test_m31_dep_out.esp"));
    QFile::remove(depIn);
    QFile::remove(depOut);
    {
        FilePaths paths;
        paths.dataDir.setPath(QDir::tempPath());
        paths.programDir.setPath(QDir::tempPath());
        NewPluginOptions mwOptions;
        mwOptions.game = GameFormat::Game::Morrowind;
        mwOptions.author = QStringLiteral("OpenCK M31 Test");
        mwOptions.masters = {MasterData(QStringLiteral("Morrowind.esm"), 0)};
        Document depDoc(QStringList(), depIn, true, mwOptions, paths);
        depDoc.save(depIn);
    }
    MigrationReport depRefused;
    QVERIFY(!migrateTes3ToTes5(depIn, depOut, QString(), Tes3To5Options(), &depRefused));
    QVERIFY(!depRefused.ok);
    QVERIFY(depRefused.error.contains(QStringLiteral("reserved retail master"), Qt::CaseInsensitive));
    QVERIFY(!QFileInfo::exists(depOut));
    QFile::remove(depIn);
    QFile::remove(depOut);
    QFile::remove(srcPath);
}

void TestTes3To5Migrator::testMeshUpgradeAndEngineLoad()
{
    QTemporaryDir outDir;
    QVERIFY(outDir.isValid());
    QTemporaryDir sourceDataDir;
    QVERIFY(sourceDataDir.isValid());

    const QString srcPath = QDir(outDir.path()).filePath(QStringLiteral("test_m33_src.esp"));
    const QString outPath = QDir(outDir.path()).filePath(QStringLiteral("test_m33_out.esp"));
    const QString reportPath = QDir(outDir.path()).filePath(QStringLiteral("migration_report.json"));
    QString error;
    QVERIFY2(writeSyntheticTes3Plugin(srcPath, &error), qPrintable(error));

    const QStringList staticModels = {
        QStringLiteral("statue"), QStringLiteral("door"), QStringLiteral("chest"),
        QStringLiteral("sword"), QStringLiteral("shield"), QStringLiteral("robe"),
        QStringLiteral("potion"), QStringLiteral("herb"), QStringLiteral("mug"),
        QStringLiteral("tome"), QStringLiteral("lamp"), QStringLiteral("guard"),
    };
    const QByteArray staticNif = buildNetImmerse4Nif(QStringLiteral("textures\\m33\\static.dds"), false);
    for (const QString& name : staticModels) {
        const QString nifPath = QDir(sourceDataDir.path()).filePath(
            QStringLiteral("meshes/m31/%1.nif").arg(name));
        QVERIFY(QDir().mkpath(QFileInfo(nifPath).absolutePath()));
        QFile file(nifPath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(staticNif), staticNif.size());
        file.close();
    }
    {
        const QString nifPath = QDir(sourceDataDir.path()).filePath(
            QStringLiteral("meshes/m31/bug.nif"));
        QVERIFY(QDir().mkpath(QFileInfo(nifPath).absolutePath()));
        QFile file(nifPath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray skinnedNif = buildNetImmerse4Nif(QStringLiteral("textures\\m33\\skinned.dds"), true);
        QCOMPARE(file.write(skinnedNif), skinnedNif.size());
        file.close();
    }

    Tes3To5Options options;
    options.sourceDataDir = sourceDataDir.path();
    QStringList progressLines;
    options.progress = [&progressLines](const QString& line) { progressLines.append(line); };
    MigrationReport report;
    QVERIFY2(migrateTes3ToTes5(srcPath, outPath, reportPath, options, &report),
             qPrintable(report.error));
    QVERIFY(report.ok);
    if (report.meshesConverted != staticModels.size())
        qWarning().noquote() << "M33 mesh warnings:\n" << report.warnings.join(QLatin1Char('\n'));
    QCOMPARE(report.meshesConverted, staticModels.size());
    QCOMPARE(report.meshesSkipped, 1);
    QVERIFY(!progressLines.isEmpty());
    const QString warnings = report.warnings.join(QLatin1Char('\n'));
    QVERIFY(warnings.contains(QStringLiteral("NIF upgrade: 'meshes\\m31\\bug.nif' skinned/animated mesh skipped")));
    QVERIFY(warnings.contains(QStringLiteral("NiSkinInstance")));

    // Static STAT mesh upgraded to Gamebryo 20.2.0.7 with geometry and texture.
    const QString upgradedStatue = QDir(outDir.path()).filePath(
        QStringLiteral("Data/meshes/m31/statue.nif"));
    QVERIFY2(QFileInfo::exists(upgradedStatue), qPrintable(upgradedStatue));
    {
        QFile file(upgradedStatue);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        QVERIFY(bytes.startsWith("Gamebryo File Format, Version 20.2.0.7"));
        QVERIFY(bytes.contains("textures/m33/static.dds"));
    }
    {
        Nif::NifParser parser;
        QVERIFY2(parser.load(upgradedStatue), qPrintable(parser.lastError()));
        QVERIFY(parser.getRoot() != nullptr);
        QVector<Nif::TriShape> shapes;
        std::function<void(const Nif::Node*)> collect = [&](const Nif::Node* node) {
            if (!node)
                return;
            for (const Nif::TriShape& shape : node->shapes)
                shapes.append(shape);
            for (const Nif::Node* child : node->children)
                collect(child);
        };
        collect(parser.getRoot());
        QVERIFY(!shapes.isEmpty());
        const Nif::TriShape& shape = shapes.first();
        QCOMPARE(shape.vertices.size(), 4);
        QCOMPARE(shape.indices.size(), 6);
        QCOMPARE(shape.normals.size(), 4);
        QCOMPARE(shape.uvs.size(), 4);
        QCOMPARE(shape.uvs.at(0).u, 0.0f);
        QCOMPARE(shape.uvs.at(2).v, 1.0f);
    }
    QVERIFY(!QFileInfo::exists(QDir(outDir.path()).filePath(
        QStringLiteral("Data/meshes/m31/bug.nif"))));

    // Report JSON carries mesh counts and the skinned warning.
    {
        QFile rf(reportPath);
        QVERIFY(rf.open(QIODevice::ReadOnly));
        QJsonParseError parseError;
        const QJsonDocument doc = QJsonDocument::fromJson(rf.readAll(), &parseError);
        QVERIFY2(parseError.error == QJsonParseError::NoError, qPrintable(parseError.errorString()));
        const QJsonObject obj = doc.object();
        QCOMPARE(obj.value(QStringLiteral("meshesConverted")).toInt(), staticModels.size());
        QCOMPARE(obj.value(QStringLiteral("meshesSkipped")).toInt(), 1);
        const QJsonArray warningArray = obj.value(QStringLiteral("warnings")).toArray();
        bool sawSkinnedWarning = false;
        for (const QJsonValue& value : warningArray) {
            if (value.toString().contains(QStringLiteral("skinned/animated mesh skipped")))
                sawSkinnedWarning = true;
        }
        QVERIFY(sawSkinnedWarning);
    }

    // Engine headless load resolves the upgraded NIFs through --data-dir.
    QString engineOutput;
    int engineExit = -1;
    const QString outputDataDir = QDir(outDir.path()).filePath(QStringLiteral("Data"));
    QVERIFY2(runEngineHeadless(outPath, engineOutput, engineExit, outputDataDir),
             qPrintable(engineOutput));
    if (engineExit != 0 || !engineOutput.contains(QStringLiteral("terrain_cells=9")) ||
        !engineOutput.contains(QStringLiteral("grounded=1")) ||
        !engineOutput.contains(QStringLiteral("fatal_errors=0")) ||
        !engineOutput.contains(QStringLiteral("leaked=0")) ||
        !engineOutput.contains(QStringLiteral("model_errors: unique=0"))) {
        qWarning().noquote() << "openck_engine M33 output:\n" << engineOutput;
    }
    QCOMPARE(engineExit, 0);
    QVERIFY(engineOutput.contains(QStringLiteral("terrain_cells=9")));
    QVERIFY(engineOutput.contains(QStringLiteral("grounded=1")));
    QVERIFY(engineOutput.contains(QStringLiteral("fatal_errors=0")));
    QVERIFY(engineOutput.contains(QStringLiteral("leaked=0")));
    QVERIFY(engineOutput.contains(QStringLiteral("model_errors: unique=0")));
    QVERIFY2(outputMetricInt(engineOutput, QStringLiteral("textured_terrain_shapes=")) > 0,
             qPrintable(engineOutput));
    QVERIFY(!engineOutput.contains(QStringLiteral("missing NIF")));

    // Retail game directories are refused as a NIF sourceDataDir.
    {
        QTemporaryDir retailRoot;
        QVERIFY(retailRoot.isValid());
        const QString retailData = QDir(retailRoot.path()).filePath(QStringLiteral("Morrowind/Data Files"));
        const QString retailNif = QDir(retailData).filePath(QStringLiteral("meshes/m31/statue.nif"));
        QVERIFY(QDir().mkpath(QFileInfo(retailNif).absolutePath()));
        QFile file(retailNif);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(staticNif), staticNif.size());
        file.close();

        QTemporaryDir retailOut;
        QVERIFY(retailOut.isValid());
        const QString retailOutPlugin = QDir(retailOut.path()).filePath(QStringLiteral("test_m33_retail.esp"));
        Tes3To5Options retailOptions;
        retailOptions.sourceDataDir = retailData;
        MigrationReport retailReport;
        QVERIFY2(migrateTes3ToTes5(srcPath, retailOutPlugin, QString(), retailOptions, &retailReport),
                 qPrintable(retailReport.error));
        QCOMPARE(retailReport.meshesConverted, 0);
        QCOMPARE(retailReport.meshesSkipped, staticModels.size() + 1);
        const QString retailWarnings = retailReport.warnings.join(QLatin1Char('\n'));
        QVERIFY(retailWarnings.contains(QStringLiteral("retail game directory")));
        QVERIFY(!QFileInfo::exists(QDir(retailOut.path()).filePath(
            QStringLiteral("Data/meshes/m31/statue.nif"))));
    }
}

QTEST_MAIN(TestTes3To5Migrator)
#include "test_tes3to5migrator.moc"
