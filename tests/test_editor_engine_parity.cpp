// Editor (Qt) <-> Engine (zero-Qt) parity checks: BC7 DDS decode, bsVersion 100
// BSTriShape NIF parse, lazy BSA v105 (LZ4) extraction, plus a conditional
// read-only live smoke over real Skyrim SE / Morrowind master + archive assets.
#include "ddsdecoder.hpp"
#include "bsaarchive.hpp"
#include "nifparser.hpp"
#include "esmreader.hpp"
#include "common.hpp"
#include "logger.hpp"
#include "model/tools/btdterrain.hpp"

#include "io/BsaReader.hpp"
#include "io/BtdReader.hpp"
#include "io/MaterialReader.hpp"
#include "io/NifReader.hpp"
#include "render/ImageLoader.hpp"

#include <lz4frame.h>
#include <zlib.h>

#include <QByteArray>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QString>
#include <QTemporaryDir>
#include <QVector>
#include <QVector3D>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#endif

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        ++g_checks;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                       \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

#define CHECK_NEAR(actual, expected, tol)                                                                              \
    do {                                                                                                               \
        ++g_checks;                                                                                                    \
        const double a_ = double(actual);                                                                              \
        const double e_ = double(expected);                                                                            \
        if (std::fabs(a_ - e_) > double(tol)) {                                                                        \
            std::fprintf(stderr, "FAIL %s:%d: %s = %.5f, expected %.5f +/- %.5f\n", __FILE__, __LINE__, #actual, a_,   \
                         e_, double(tol));                                                                             \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

struct Bytes {
    std::vector<uint8_t> b;

    void U8(uint8_t v) { b.push_back(v); }
    void U16(uint16_t v)
    {
        b.push_back(static_cast<uint8_t>(v & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
    }
    void U32(uint32_t v)
    {
        b.push_back(static_cast<uint8_t>(v & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 16) & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 24) & 0xff));
    }
    void U64(uint64_t v)
    {
        U32(static_cast<uint32_t>(v & 0xffffffffu));
        U32(static_cast<uint32_t>(v >> 32));
    }
    void I32(int32_t v) { U32(static_cast<uint32_t>(v)); }
    void F32(float v)
    {
        uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        U32(bits);
    }
    void Raw(const void *data, size_t size)
    {
        const uint8_t *p = static_cast<const uint8_t *>(data);
        b.insert(b.end(), p, p + size);
    }
    void Str(const std::string &s) { Raw(s.data(), s.size()); }
    void SizedString(const std::string &s)
    {
        U32(static_cast<uint32_t>(s.size()));
        Str(s);
    }
    void ExportString(const std::string &s)
    {
        U8(static_cast<uint8_t>(s.size() + 1));
        Str(s);
        U8(0);
    }
    void Append(const Bytes &other) { b.insert(b.end(), other.b.begin(), other.b.end()); }
    void Zeros(size_t n) { b.insert(b.end(), n, 0); }
};

bool WriteFile(const QString &path, const Bytes &bytes)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return file.write(reinterpret_cast<const char *>(bytes.b.data()), static_cast<qint64>(bytes.b.size()))
           == static_cast<qint64>(bytes.b.size());
}

double WorkingSetMb()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
        return double(counters.WorkingSetSize) / (1024.0 * 1024.0);
#endif
    return 0.0;
}

QString NormalizePath(QString path)
{
    path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    return path.toLower();
}

// ---------------------------------------------------------------------------
// BC7 DDS
// ---------------------------------------------------------------------------

Bytes MakeDx10Dds(uint32_t dxgiFormat, const Bytes &payload, uint32_t width = 4, uint32_t height = 4)
{
    Bytes out;
    out.Str("DDS ");
    out.U32(124);
    out.U32(0x00081007u);
    out.U32(height);
    out.U32(width);
    out.U32(static_cast<uint32_t>(payload.b.size()));
    out.U32(0);
    out.U32(1);
    out.Zeros(44);
    out.U32(32);
    out.U32(0x4u);
    out.U32(0x30315844u); // "DX10"
    out.Zeros(20);
    out.Zeros(20);
    out.U32(dxgiFormat);
    out.U32(3); // TEXTURE2D
    out.U32(0);
    out.U32(1);
    out.U32(0);
    out.Append(payload);
    return out;
}

void AppendBits(std::vector<uint8_t> &bytes, uint64_t &bitPos, uint32_t value, int count)
{
    for (int i = 0; i < count; ++i) {
        const size_t index = static_cast<size_t>(bitPos >> 3);
        if (index >= bytes.size())
            bytes.push_back(0);
        if ((value >> i) & 1u)
            bytes[index] |= static_cast<uint8_t>(1u << (bitPos & 7u));
        ++bitPos;
    }
}

Bytes MakeBc7Mode6Block()
{
    // Mode 6: 7-bit mode, 8 x 7-bit endpoints, two p-bits, 16 4-bit indices
    // (the first anchor index carries 3 bits).
    Bytes out;
    out.Zeros(16);
    uint64_t bitPos = 0;
    AppendBits(out.b, bitPos, 0x40u, 7); // mode 6
    const uint32_t fields[8] = {100, 10, 40, 50, 20, 110, 127, 60}; // r0,r1,g0,g1,b0,b1,a0,a1
    for (uint32_t field : fields)
        AppendBits(out.b, bitPos, field, 7);
    AppendBits(out.b, bitPos, 1, 1); // p0
    AppendBits(out.b, bitPos, 0, 1); // p1
    const uint32_t indices[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    for (int i = 0; i < 16; ++i)
        AppendBits(out.b, bitPos, indices[i], i == 0 ? 3 : 4);
    return out;
}

void TestDdsBc7Parity()
{
    const Bytes block = MakeBc7Mode6Block();
    const Bytes dds = MakeDx10Dds(98u, block);
    const QByteArray qbytes(reinterpret_cast<const char *>(dds.b.data()), static_cast<int>(dds.b.size()));
    const QImage editorImage = DdsDecoder::decode(qbytes);

    openck::RgbaImage engineImage;
    std::string engineError;
    const bool engineOk =
        openck::DecodeDds(dds.b.data(), dds.b.size(), engineImage, engineError);

    CHECK(!editorImage.isNull());
    CHECK(editorImage.width() == 4 && editorImage.height() == 4);
    CHECK(engineOk);
    CHECK(engineImage.width == 4 && engineImage.height == 4);
    CHECK(engineImage.pixels.size() == 64u);

    int mismatchedPixels = 0;
    if (!editorImage.isNull() && engineImage.pixels.size() == 64u) {
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) {
                const QRgb c = editorImage.pixel(x, y);
                const uint8_t *e = engineImage.pixels.data() + (size_t(y) * 4u + size_t(x)) * 4u;
                if (qRed(c) != e[0] || qGreen(c) != e[1] || qBlue(c) != e[2] || qAlpha(c) != e[3]) {
                    if (mismatchedPixels < 4)
                        std::fprintf(stderr,
                                     "BC7 mismatch pixel (%d,%d): editor=(%d,%d,%d,%d) engine=(%d,%d,%d,%d)\n", x, y,
                                     qRed(c), qGreen(c), qBlue(c), qAlpha(c), e[0], e[1], e[2], e[3]);
                    ++mismatchedPixels;
                }
            }
        }
    }
    CHECK(mismatchedPixels == 0);

    // sRGB flag selects the same BC7 decoder in both implementations.
    const Bytes srgbDds = MakeDx10Dds(99u, block);
    const QByteArray srgbBytes(reinterpret_cast<const char *>(srgbDds.b.data()),
                               static_cast<int>(srgbDds.b.size()));
    const QImage srgbImage = DdsDecoder::decode(srgbBytes);
    openck::RgbaImage srgbEngine;
    CHECK(!srgbImage.isNull());
    CHECK(openck::DecodeDds(srgbDds.b.data(), srgbDds.b.size(), srgbEngine, engineError));

    // Invalid BC7 mode bits must be rejected by both loaders.
    Bytes badPayload;
    badPayload.Zeros(16);
    const Bytes badDds = MakeDx10Dds(99u, badPayload);
    const QByteArray badBytes(reinterpret_cast<const char *>(badDds.b.data()),
                              static_cast<int>(badDds.b.size()));
    CHECK(DdsDecoder::decode(badBytes).isNull());
    openck::RgbaImage badEngine;
    CHECK(!openck::DecodeDds(badDds.b.data(), badDds.b.size(), badEngine, engineError));

    // Truncated BC7 payload must not read past the byte array.
    const QByteArray truncated = badBytes.left(badBytes.size() - 8);
    CHECK(DdsDecoder::decode(truncated).isNull());

    std::printf("  DDS BC7: editor=%dx%d engine=%dx%d pixels_match=%d srgb=ok malformed_rejected=%d truncated_rejected=1\n",
                editorImage.width(), editorImage.height(), int(engineImage.width), int(engineImage.height),
                mismatchedPixels == 0 ? 1 : 0,
                DdsDecoder::decode(badBytes).isNull() ? 1 : 0);
}

// ---------------------------------------------------------------------------
// bsVersion 100 BSTriShape NIF
// ---------------------------------------------------------------------------

uint16_t HalfBits(float value)
{
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const uint32_t sign = (bits >> 16) & 0x8000u;
    const int32_t exponent = static_cast<int32_t>((bits >> 23) & 0xffu) - 127 + 15;
    const uint32_t mantissa = bits & 0x7fffffu;
    if (((bits >> 23) & 0xffu) == 0)
        return static_cast<uint16_t>(sign);
    if (exponent <= 0)
        return static_cast<uint16_t>(sign);
    if (exponent >= 31)
        return static_cast<uint16_t>(sign | 0x7c00u);
    return static_cast<uint16_t>(sign | (uint32_t(exponent) << 10) | (mantissa >> 13));
}

Bytes BuildSyntheticSkyrimNif()
{
    const std::string texture = "textures\\test\\synthetic.dds";
    const std::string normalTexture = "textures\\test\\synthetic_n.dds";

    // VertexDesc: stride 24, UV at dword 4, normal at dword 5, attrs 0x0b
    // (position + UV + packed normal) in the 0x0b << 44 field.
    const uint64_t desc = uint64_t(6u) | (uint64_t(4u) << 8) | (uint64_t(5u) << 16) |
                          (uint64_t(0x0bu) << 44);

    Bytes vertices;
    const float positions[3][3] = {{10.0f, 20.0f, 30.0f}, {40.0f, 20.0f, 30.0f}, {10.0f, 50.0f, 30.0f}};
    const float uvs[3][2] = {{0.5f, 0.25f}, {1.0f, 0.25f}, {0.5f, 1.0f}};
    for (int i = 0; i < 3; ++i) {
        vertices.F32(positions[i][0]);
        vertices.F32(positions[i][1]);
        vertices.F32(positions[i][2]);
        vertices.F32(0.0f); // tangent X / unused
        vertices.U16(HalfBits(uvs[i][0]));
        vertices.U16(HalfBits(uvs[i][1]));
        vertices.U8(0);
        vertices.U8(0);
        vertices.U8(127);
        vertices.U8(0);
    }
    Bytes indices;
    indices.U16(0);
    indices.U16(1);
    indices.U16(2);

    Bytes shape;
    shape.U32(1); // name "ParityShape"
    shape.U32(0); // extra data list count
    shape.I32(-1); // controller
    shape.U32(0x0008000eu);
    shape.F32(0.0f);
    shape.F32(0.0f);
    shape.F32(0.0f);
    for (int i = 0; i < 9; ++i)
        shape.F32((i % 4) == 0 ? 1.0f : 0.0f);
    shape.F32(1.0f); // scale
    shape.I32(-1);   // collision object
    shape.Zeros(16); // bounds
    shape.I32(-1);   // skin
    shape.I32(2);    // shader property block 2
    shape.I32(-1);   // alpha property
    shape.U64(desc);
    shape.U16(1); // triangles
    shape.U16(3); // vertices
    shape.U32(static_cast<uint32_t>(vertices.b.size() + indices.b.size()));
    shape.Append(vertices);
    shape.Append(indices);
    shape.U32(0); // particle data size

    Bytes lighting;
    lighting.U32(0); // shader type
    lighting.I32(-1); // name
    lighting.U32(0); // extra data list count
    lighting.I32(-1); // controller
    lighting.U32(0x80400003u);
    lighting.U32(0x00000021u);
    lighting.F32(0.0f);
    lighting.F32(0.0f);
    lighting.F32(1.0f);
    lighting.F32(1.0f);
    lighting.I32(3); // BSShaderTextureSet block 3
    lighting.Zeros(56);

    Bytes texSet;
    texSet.U32(2);
    texSet.SizedString(texture);
    texSet.SizedString(normalTexture);

    Bytes root;
    root.U32(0); // name "ParityRoot"
    root.U32(0); // extra data list count
    root.I32(-1); // controller
    root.U32(0x0008000eu);
    root.F32(0.0f);
    root.F32(0.0f);
    root.F32(0.0f);
    for (int i = 0; i < 9; ++i)
        root.F32((i % 4) == 0 ? 1.0f : 0.0f);
    root.F32(1.0f);
    root.I32(-1);
    root.U32(1); // children
    root.I32(1);
    root.U32(0); // effects

    const char *blockTypes[] = {"BSFadeNode", "BSTriShape", "BSLightingShaderProperty", "BSShaderTextureSet"};
    const Bytes payloads[] = {root, shape, lighting, texSet};
    const uint16_t typeIndices[] = {0, 1, 2, 3};
    const std::string strings[] = {"ParityRoot", "ParityShape"};

    Bytes out;
    out.Str("Gamebryo File Format, Version 20.2.0.7\n");
    out.U32(0x14020007u);
    out.U8(1);
    out.U32(12);
    out.U32(4);
    out.U32(100);
    out.ExportString("OpenCK parity");
    out.ExportString("");
    out.ExportString("");
    out.U16(4);
    for (const char *type : blockTypes)
        out.SizedString(type);
    for (uint16_t index : typeIndices)
        out.U16(index);
    for (const Bytes &payload : payloads)
        out.U32(static_cast<uint32_t>(payload.b.size()));
    out.U32(2);
    out.U32(16);
    for (const std::string &s : strings)
        out.SizedString(s);
    out.U32(0); // groups
    for (const Bytes &payload : payloads)
        out.Append(payload);
    out.U32(1);
    out.I32(0);
    return out;
}

void CollectShapes(const Nif::Node *node, QVector<Nif::TriShape> &out)
{
    if (!node)
        return;
    for (const Nif::TriShape &shape : node->shapes)
        out.append(shape);
    for (const Nif::Node *child : node->children)
        CollectShapes(child, out);
}

void TestNifParity()
{
    const Bytes nif = BuildSyntheticSkyrimNif();
    QTemporaryDir temp;
    CHECK(temp.isValid());
    const QString nifPath = temp.filePath(QStringLiteral("parity_bs100.nif"));
    CHECK(WriteFile(nifPath, nif));

    openck::NifModel engineModel;
    std::string engineError;
    const bool engineOk = openck::NifReader::Parse(nif.b.data(), nif.b.size(), engineModel, engineError);
    CHECK(engineOk);
    if (!engineOk)
        std::fprintf(stderr, "engine NIF error: %s\n", engineError.c_str());

    Nif::NifParser editorParser;
    const bool editorOk = editorParser.load(nifPath);
    CHECK(editorOk);
    if (!editorOk)
        std::fprintf(stderr, "editor NIF error: %s\n", qPrintable(editorParser.lastError()));

    QVector<Nif::TriShape> editorShapes;
    CollectShapes(editorParser.getRoot(), editorShapes);
    int editorVertices = 0;
    for (const Nif::TriShape &shape : editorShapes)
        editorVertices += shape.vertices.size();

    CHECK(engineModel.shapeCount == 1u);
    CHECK(editorParser.shapeCount() == 1);
    CHECK(engineModel.vertices.size() == 3u);
    CHECK(engineModel.indices.size() == 3u);
    CHECK(editorVertices == 3);
    CHECK(engineModel.shapes.size() == 1u);
    CHECK(editorShapes.size() == 1);

    bool verticesMatch = false;
    bool uvsMatch = false;
    QString editorTexture;
    std::string engineTexture;
    if (engineModel.shapes.size() == 1u && editorShapes.size() == 1 && editorShapes[0].vertices.size() == 3 &&
        engineModel.vertices.size() == 3u) {
        const Nif::TriShape &es = editorShapes[0];
        verticesMatch = true;
        uvsMatch = true;
        for (int i = 0; i < 3; ++i) {
            const Nif::Vector3 &v = es.vertices[i];
            const openck::NifVertex &e = engineModel.vertices[size_t(i)];
            // Editor keeps raw Z-up game centimetres; engine converts to Y-up metres.
            if (std::fabs(e.px - float(v.x) * 0.01f) > 1e-4f ||
                std::fabs(e.py - float(v.z) * 0.01f) > 1e-4f ||
                std::fabs(e.pz + float(v.y) * 0.01f) > 1e-4f)
                verticesMatch = false;
            if (i < es.uvs.size() &&
                (std::fabs(e.u - es.uvs[i].u) > 1e-3f || std::fabs(e.v - es.uvs[i].v) > 1e-3f))
                uvsMatch = false;
        }
        editorTexture = NormalizePath(es.texture);
        engineTexture = NormalizePath(QString::fromStdString(engineModel.shapes[0].diffuseTexture)).toStdString();
    }
    CHECK(verticesMatch);
    CHECK(uvsMatch);
    CHECK(editorTexture == QStringLiteral("textures/test/synthetic.dds"));
    CHECK(engineTexture == "textures/test/synthetic.dds");
    CHECK(editorTexture.toStdString() == engineTexture);

    std::printf("  NIF bsVersion100: editor shapes=%d verts=%d tex='%s' | engine shapes=%u verts=%zu tex='%s' | "
                "vertex_match=%d uv_match=%d tex_match=%d\n",
                editorParser.shapeCount(), editorVertices, editorTexture.toUtf8().constData(),
                engineModel.shapeCount, engineModel.vertices.size(), engineTexture.c_str(),
                verticesMatch ? 1 : 0, uvsMatch ? 1 : 0,
                editorTexture.toStdString() == engineTexture ? 1 : 0);
}

// ---------------------------------------------------------------------------
// BSA v105 (LZ4) lazy extraction
// ---------------------------------------------------------------------------

QByteArray CompressLz4Frame(const QByteArray &plain)
{
    const size_t capacity = LZ4F_compressFrameBound(static_cast<size_t>(plain.size()), nullptr);
    QByteArray frame(static_cast<int>(capacity), '\0');
    const size_t written = LZ4F_compressFrame(frame.data(), capacity, plain.constData(),
                                              static_cast<size_t>(plain.size()), nullptr);
    if (LZ4F_isError(written))
        return QByteArray();
    frame.resize(static_cast<int>(written));
    return frame;
}

Bytes BuildSyntheticBsa105(const QByteArray &plain, const QByteArray &frame)
{
    const std::string folder = "test";
    const std::string fileName = "file.bin";
    const std::string embedName = "test\\file.bin";
    const uint8_t embedLength = static_cast<uint8_t>(embedName.size() + 1);

    const uint32_t folderNameBytes = static_cast<uint32_t>(folder.size()) + 1u; // NUL-terminated name payload
    const uint32_t fileNameBytes = static_cast<uint32_t>(fileName.size()) + 1u;
    const uint32_t flags = 0x0001u | 0x0002u | 0x0004u | 0x0100u; // names + compressed + embedded names
    const uint32_t folderRecordSize = 24u;
    const uint64_t folderBlockOffset = 36u + folderRecordSize;
    const uint32_t folderBlockSize = 1u + static_cast<uint32_t>(folder.size()) + 1u + 16u;
    const uint64_t blocksEnd = folderBlockOffset + folderBlockSize;
    const uint64_t storedOffset = folderBlockOffset + fileNameBytes;
    const uint64_t dataStart = blocksEnd + fileNameBytes;

    Bytes payload;
    payload.U8(embedLength);
    payload.Str(embedName);
    payload.U8(0);
    payload.U32(static_cast<uint32_t>(plain.size()));
    payload.Raw(frame.constData(), static_cast<size_t>(frame.size()));

    Bytes out;
    out.Str("BSA");
    out.U8(0);
    out.U32(105);
    out.U32(36);
    out.U32(flags);
    out.U32(1); // folders
    out.U32(1); // files
    out.U32(folderNameBytes);
    out.U32(fileNameBytes);
    out.U32(0);

    // Folder record (v105: 24 bytes, offset is a u64 at byte 16).
    out.U64(0x1122334455667788ull);
    out.U32(1);
    out.U32(0);
    out.U64(storedOffset);

    // Folder block.
    out.U8(static_cast<uint8_t>(folder.size() + 1));
    out.Str(folder);
    out.U8(0);
    out.U64(0xaabbccddeeff0011ull);
    out.U32(static_cast<uint32_t>(payload.b.size())); // no per-file compressed bit: archive is compressed
    out.U32(static_cast<uint32_t>(dataStart));

    // File-name table.
    out.Str(fileName);
    out.U8(0);
    out.Append(payload);
    return out;
}

void TestBsa105Parity()
{
    QByteArray plain;
    for (int i = 0; i < 4096; ++i)
        plain.append(static_cast<char>('A' + (i % 17)));
    const QByteArray frame = CompressLz4Frame(plain);
    CHECK(!frame.isEmpty());

    const Bytes archiveBytes = BuildSyntheticBsa105(plain, frame);
    QTemporaryDir temp;
    CHECK(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("parity_v105.bsa"));
    CHECK(WriteFile(path, archiveBytes));

    openck::BsaReader engineReader;
    std::string engineError;
    const bool engineOpened = engineReader.LoadFile(path.toStdString(), &engineError);
    CHECK(engineOpened);
    if (!engineOpened)
        std::fprintf(stderr, "engine BSA error: %s\n", engineError.c_str());
    CHECK(engineReader.IsFileBacked());
    CHECK(engineReader.EntryCount() == 1);
    std::vector<uint8_t> engineData;
    const bool engineExtracted = engineReader.Extract("test/file.bin", engineData, &engineError);
    CHECK(engineExtracted);
    CHECK(engineData.size() == static_cast<size_t>(plain.size()));
    CHECK(engineError.empty());

    BsaArchive editorArchive;
    const bool editorOpened = editorArchive.open(path);
    CHECK(editorOpened);
    CHECK(editorArchive.fileCount() == 1);
    CHECK(editorArchive.version() == 0x69);
    QByteArray editorData;
    const bool editorExtracted = editorArchive.readData(0, editorData);
    CHECK(editorExtracted);
    CHECK(editorData.size() == plain.size());

    const bool bytesMatch = engineData.size() == static_cast<size_t>(editorData.size()) &&
                            (engineData.empty() ||
                             std::memcmp(engineData.data(), editorData.constData(), engineData.size()) == 0);
    CHECK(bytesMatch);
    CHECK(editorData == plain);

    std::printf("  BSA v105 LZ4: editor files=%d bytes=%d | engine files=%zu bytes=%zu file_backed=%d | match=%d\n",
                editorArchive.fileCount(), int(editorData.size()), engineReader.EntryCount(), engineData.size(),
                engineReader.IsFileBacked() ? 1 : 0, bytesMatch ? 1 : 0);
}

// ---------------------------------------------------------------------------
// Starfield Material Color baseTint + BTDB parity
// ---------------------------------------------------------------------------

void TestStarfieldMaterialParity()
{
    auto parseMat = [](const std::string &json, openck::MaterialInfo &out, std::string &err) {
        return openck::ParseStarfieldMat(reinterpret_cast<const uint8_t *>(json.data()), json.size(), out, &err);
    };

    // Painted color with explicit weight w = 0.5: mix(c) = 1.0 + (c - 1.0) * 0.5
    {
        openck::MaterialInfo mat;
        std::string err;
        const std::string json = R"({"Color":{"r":0.2,"g":0.5,"b":0.8,"w":0.5}})";
        CHECK(parseMat(json, mat, err));
        CHECK(mat.hasBaseTint);
        CHECK_NEAR(mat.baseTint[0], 0.6f, 1e-4f);
        CHECK_NEAR(mat.baseTint[1], 0.75f, 1e-4f);
        CHECK_NEAR(mat.baseTint[2], 0.9f, 1e-4f);
    }

    // Painted color with w = 0.0 (falls back to full weight s = 1.0 when rgb != 0)
    {
        openck::MaterialInfo mat;
        std::string err;
        const std::string json = R"({"Color":{"r":0.25,"g":0.5,"b":0.75,"w":0.0}})";
        CHECK(parseMat(json, mat, err));
        CHECK(mat.hasBaseTint);
        CHECK_NEAR(mat.baseTint[0], 0.25f, 1e-4f);
        CHECK_NEAR(mat.baseTint[1], 0.5f, 1e-4f);
        CHECK_NEAR(mat.baseTint[2], 0.75f, 1e-4f);
    }

    // Unset black (r=g=b=w=0) must NOT set hasBaseTint.
    {
        openck::MaterialInfo mat;
        std::string err;
        const std::string json = R"({"Color":{"r":0.0,"g":0.0,"b":0.0,"w":0.0}})";
        CHECK(parseMat(json, mat, err));
        CHECK(!mat.hasBaseTint);
        CHECK_NEAR(mat.baseTint[0], 1.0f, 1e-4f);
        CHECK_NEAR(mat.baseTint[1], 1.0f, 1e-4f);
        CHECK_NEAR(mat.baseTint[2], 1.0f, 1e-4f);
    }

    // Painted via baseTint alias with full weight w = 1.0
    {
        openck::MaterialInfo mat;
        std::string err;
        const std::string json = R"({"baseTint":{"r":0.9,"g":0.1,"b":0.3,"w":1.0}})";
        CHECK(parseMat(json, mat, err));
        CHECK(mat.hasBaseTint);
        CHECK_NEAR(mat.baseTint[0], 0.9f, 1e-4f);
        CHECK_NEAR(mat.baseTint[1], 0.1f, 1e-4f);
        CHECK_NEAR(mat.baseTint[2], 0.3f, 1e-4f);
    }

    std::printf("  Starfield MAT baseTint: painted_w0.5=ok painted_w0=ok unset_black=ok alias_w1=ok\n");
}

void TestStarfieldBtdParity()
{
    // Minimal synthetic Starfield BTDB v6: 256x256 -> 2x2 cells ([-1..0] x [-1..0]).
    constexpr uint32_t kRes = 256u;
    constexpr uint32_t kCellsX = 2u;
    constexpr uint32_t kCellsY = 2u;
    constexpr uint32_t kCellCount = kCellsX * kCellsY;
    constexpr uint32_t kLod4Samples = kCellCount * 64u; // 128 bytes/cell = 64 u16/cell
    constexpr uint32_t kLtexIds[2] = {0x00123456u, 0x00ABCDEFu};

    Bytes btd;
    btd.Str("BTDB");
    btd.U32(6u);      // version
    btd.F32(-10.0f);  // minHeight
    btd.F32(90.0f);   // maxHeight
    btd.U32(kRes);    // resX
    btd.U32(kRes);    // resY
    btd.I32(0);       // minCellX (0 => Starfield variant)
    btd.I32(0);       // minCellY
    btd.I32(0);       // maxCellX
    btd.I32(0);       // maxCellY
    btd.U32(2u);      // ltexCount
    btd.U32(kLtexIds[0]);
    btd.U32(kLtexIds[1]);

    // Per-cell min/max height map (8 bytes/cell).
    btd.Zeros(size_t(kCellCount) * 8u);

    // Per-quadrant LTEX indices (32 bytes/cell).
    std::vector<uint8_t> expectedQuad(size_t(kCellCount) * 32u);
    for (size_t c = 0; c < kCellCount; ++c) {
        for (size_t i = 0; i < 32u; ++i)
            expectedQuad[c * 32u + i] = static_cast<uint8_t>((c * 17u + i) & 0xFFu);
    }
    btd.Raw(expectedQuad.data(), expectedQuad.size());

    // LOD4 height and land-texture maps (128 bytes/cell each).
    std::vector<uint16_t> expectedLod4H(kLod4Samples);
    std::vector<uint16_t> expectedLod4T(kLod4Samples);
    for (uint32_t i = 0; i < kLod4Samples; ++i) {
        expectedLod4H[i] = static_cast<uint16_t>((i * 197u + 13u) & 0xFFFFu);
        expectedLod4T[i] = static_cast<uint16_t>((i * 31u + 7u) & 0xFFFFu);
    }
    for (uint16_t v : expectedLod4H)
        btd.U16(v);
    for (uint16_t v : expectedLod4T)
        btd.U16(v);

    // LOD3 (1x1), LOD2 (1x1), LOD1 (1x1) block tables (8 bytes each).
    btd.Zeros(3u * 8u);

    // Prepare zlib-compressed LOD0 block for cell (-1, -1) (index 0).
    constexpr size_t kSamples = openck::BtdReader::kCellSampleCount;
    std::vector<uint16_t> expectedCellH(kSamples);
    std::vector<uint16_t> expectedCellT(kSamples);
    std::vector<uint8_t> rawLod0(kSamples * 4u);
    for (size_t i = 0; i < kSamples; ++i) {
        expectedCellH[i] = static_cast<uint16_t>((i * 13u + 5u) & 0xFFFFu);
        expectedCellT[i] = static_cast<uint16_t>((i * 3u + 1u) & 0x00FFu);
        rawLod0[i * 2u] = static_cast<uint8_t>(expectedCellH[i] & 0xFFu);
        rawLod0[i * 2u + 1u] = static_cast<uint8_t>((expectedCellH[i] >> 8) & 0xFFu);
        rawLod0[32768u + i * 2u] = static_cast<uint8_t>(expectedCellT[i] & 0xFFu);
        rawLod0[32768u + i * 2u + 1u] = static_cast<uint8_t>((expectedCellT[i] >> 8) & 0xFFu);
    }
    uLongf compBound = compressBound(static_cast<uLong>(rawLod0.size()));
    std::vector<uint8_t> compLod0(static_cast<size_t>(compBound));
    const int zrc = compress2(reinterpret_cast<Bytef *>(compLod0.data()), &compBound,
                              reinterpret_cast<const Bytef *>(rawLod0.data()),
                              static_cast<uLong>(rawLod0.size()), Z_DEFAULT_COMPRESSION);
    CHECK(zrc == Z_OK);
    compLod0.resize(static_cast<size_t>(compBound));

    // LOD0 block table (4 entries * 8 bytes). Only cell 0 is populated.
    btd.U32(0u);
    btd.U32(static_cast<uint32_t>(compLod0.size()));
    btd.Zeros(3u * 8u);
    btd.Raw(compLod0.data(), compLod0.size());

    // Engine read via openck::BtdReader
    openck::BtdReader engineReader;
    std::string engineErr;
    CHECK(engineReader.LoadMemory(btd.b.data(), btd.b.size(), &engineErr));
    const openck::BtdHeader &eh = engineReader.Header();
    CHECK(eh.isStarfield);
    CHECK(eh.version == 6u);
    CHECK_NEAR(eh.minHeight, -10.0f, 1e-4f);
    CHECK_NEAR(eh.maxHeight, 90.0f, 1e-4f);
    CHECK(eh.resX == kRes && eh.resY == kRes);
    CHECK(eh.minCellX == -1 && eh.minCellY == -1);
    CHECK(eh.maxCellX == 0 && eh.maxCellY == 0);
    CHECK(eh.cellCountX == kCellsX && eh.cellCountY == kCellsY);
    CHECK(eh.ltexCount == 2u);
    CHECK(eh.ltexFormIds.size() == 2u && eh.ltexFormIds[0] == kLtexIds[0] && eh.ltexFormIds[1] == kLtexIds[1]);

    std::vector<uint16_t> engineLod4H, engineLod4T;
    CHECK(engineReader.LoadLod4Maps(engineLod4H, engineLod4T, &engineErr));
    CHECK(engineLod4H == expectedLod4H);
    CHECK(engineLod4T == expectedLod4T);

    bool quadMatch = true;
    for (uint32_t cy = 0; cy < kCellsY; ++cy) {
        for (uint32_t cx = 0; cx < kCellsX; ++cx) {
            uint8_t quad[32] = {};
            CHECK(engineReader.LoadCellQuadrantLtex(eh.minCellX + int32_t(cx),
                                                     eh.minCellY + int32_t(cy), quad, &engineErr));
            const size_t base = (size_t(cy) * kCellsX + size_t(cx)) * 32u;
            if (std::memcmp(quad, expectedQuad.data() + base, 32u) != 0)
                quadMatch = false;
        }
    }
    CHECK(quadMatch);

    std::vector<uint16_t> engineCellH, engineCellT;
    CHECK(engineReader.LoadCellRaw(eh.minCellX, eh.minCellY, engineCellH, engineCellT, &engineErr));
    CHECK(engineCellH == expectedCellH);
    CHECK(engineCellT == expectedCellT);

    // Editor read via BtdTerrain::read
    const QByteArray qbytes(reinterpret_cast<const char *>(btd.b.data()), static_cast<int>(btd.b.size()));
    const BtdTerrain editor = BtdTerrain::read(qbytes);
    CHECK(editor.ok);
    CHECK(editor.version == eh.version);
    CHECK_NEAR(editor.worldHeightMin, eh.minHeight, 1e-4f);
    CHECK_NEAR(editor.worldHeightMax, eh.maxHeight, 1e-4f);
    CHECK(editor.resX == eh.resX && editor.resY == eh.resY);
    CHECK(editor.cellMinX == eh.minCellX && editor.cellMinY == eh.minCellY);
    CHECK(editor.cellMaxX == eh.maxCellX && editor.cellMaxY == eh.maxCellY);
    CHECK(editor.nCellsX == eh.cellCountX && editor.nCellsY == eh.cellCountY);
    CHECK(editor.ltexCount == eh.ltexCount);
    CHECK(editor.ltexFormIds.size() == 2 && editor.ltexFormIds[0] == eh.ltexFormIds[0] &&
          editor.ltexFormIds[1] == eh.ltexFormIds[1]);

    CHECK(editor.heightMapLOD4.size() == static_cast<int>(engineLod4H.size()));
    CHECK(editor.landTexturesLOD4.size() == static_cast<int>(engineLod4T.size()));
    bool lod4Match = (editor.heightMapLOD4.size() == static_cast<int>(engineLod4H.size()) &&
                      editor.landTexturesLOD4.size() == static_cast<int>(engineLod4T.size()));
    if (lod4Match) {
        for (size_t i = 0; i < engineLod4H.size(); ++i) {
            if (editor.heightMapLOD4[static_cast<int>(i)] != engineLod4H[i] ||
                editor.landTexturesLOD4[static_cast<int>(i)] != engineLod4T[i]) {
                lod4Match = false;
                break;
            }
        }
    }
    CHECK(lod4Match);

    CHECK(editor.cellHeightMap.size() == static_cast<int>(engineCellH.size()));
    CHECK(editor.cellLandTextures.size() == static_cast<int>(engineCellT.size()));
    bool lod0Match = (editor.cellHeightMap.size() == static_cast<int>(engineCellH.size()) &&
                      editor.cellLandTextures.size() == static_cast<int>(engineCellT.size()));
    if (lod0Match) {
        for (size_t i = 0; i < engineCellH.size(); ++i) {
            if (editor.cellHeightMap[static_cast<int>(i)] != engineCellH[i] ||
                editor.cellLandTextures[static_cast<int>(i)] != engineCellT[i]) {
                lod0Match = false;
                break;
            }
        }
    }
    CHECK(lod0Match);

    std::printf("  Starfield BTDB v6: header_match=1 quad_ltex_match=%d lod4_match=%d lod0_match=%d\n",
                quadMatch ? 1 : 0, lod4Match ? 1 : 0, lod0Match ? 1 : 0);
}

// ---------------------------------------------------------------------------
// Conditional live smoke (read-only over real installs)
// ---------------------------------------------------------------------------

struct LiveEsmStats {
    bool present = false;
    bool ok = false;
    bool tes3 = false;
    int records = 0;
    int cells = 0;
    bool cellHeaderOk = false;
};

QString ExistingPath(const QString &env, const QString &fallback)
{
    const QString fromEnv = qEnvironmentVariable(env.toUtf8().constData());
    if (!fromEnv.isEmpty() && QFileInfo::exists(fromEnv))
        return fromEnv;
    return QFileInfo::exists(fallback) ? fallback : QString();
}

LiveEsmStats SmokeEsm(const QString &path, bool expectTes3)
{
    LiveEsmStats stats;
    if (path.isEmpty() || !QFileInfo::exists(path))
        return stats;
    stats.present = true;
    try {
        ESMReader reader(path);
        reader.open();
        const Header &header = reader.getHeader();
        stats.tes3 = reader.tes3();
        stats.records = header.numRecords;
        QVector<RecordIndexEntry> index;
        reader.buildRecordIndex(index);
        qint64 firstCell = -1;
        for (const RecordIndexEntry &entry : index) {
            if (entry.type == NAME('CELL')) {
                ++stats.cells;
                if (firstCell < 0)
                    firstCell = entry.offset;
            }
        }
        if (firstCell >= 0) {
            reader.seekTo(firstCell);
            const NAME record = reader.readName();
            const auto recordHeader = reader.readHeader();
            stats.cellHeaderOk = (record == NAME('CELL') && recordHeader.size > 0);
        }
        stats.ok = stats.tes3 == expectTes3 && stats.records > 1000 && stats.cells > 0 && stats.cellHeaderOk;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "ESM smoke exception for %s: %s\n", path.toUtf8().constData(), e.what());
        stats.ok = false;
    }
    return stats;
}

struct LiveNifStats {
    bool ok = false;
    int shapes = 0;
    int vertices = 0;
    QString entry;
};

LiveNifStats SmokeNifFromBsa(const QString &bsaPath, const QString &preferredSuffix, const QString &outputPath)
{
    LiveNifStats stats;
    if (!QFileInfo::exists(bsaPath))
        return stats;
    BsaArchive archive;
    if (!archive.open(bsaPath))
        return stats;
    int chosen = -1;
    int firstNif = -1;
    for (int i = 0; i < archive.fileCount(); ++i) {
        const QString &full = archive.entries().at(i).fullPath;
        if (!full.endsWith(QStringLiteral(".nif"), Qt::CaseInsensitive))
            continue;
        if (firstNif < 0)
            firstNif = i;
        if (!preferredSuffix.isEmpty() && full.endsWith(preferredSuffix, Qt::CaseInsensitive)) {
            chosen = i;
            break;
        }
    }
    if (chosen < 0)
        chosen = firstNif;
    if (chosen < 0)
        return stats;
    stats.entry = archive.entries().at(chosen).fullPath;
    if (!archive.extract(static_cast<quint32>(chosen), outputPath))
        return stats;
    Nif::NifParser parser;
    if (!parser.load(outputPath))
        return stats;
    stats.shapes = parser.shapeCount();
    stats.vertices = parser.totalVertexCount();
    stats.ok = stats.shapes > 0 && stats.vertices > 0;
    return stats;
}

struct LiveDdsStats {
    bool ok = false;
    int width = 0;
    int height = 0;
    QString entry;
    int attempts = 0;
};

LiveDdsStats SmokeDdsFromBsa(const QString &bsaPath, const QString &preferredSubstring)
{
    LiveDdsStats stats;
    if (!QFileInfo::exists(bsaPath))
        return stats;
    BsaArchive archive;
    if (!archive.open(bsaPath))
        return stats;
    QVector<int> candidates;
    QVector<int> fallback;
    for (int i = 0; i < archive.fileCount(); ++i) {
        const QString &full = archive.entries().at(i).fullPath;
        if (!full.endsWith(QStringLiteral(".dds"), Qt::CaseInsensitive))
            continue;
        if (!preferredSubstring.isEmpty() && full.contains(preferredSubstring, Qt::CaseInsensitive))
            candidates.append(i);
        else if (fallback.size() < 16)
            fallback.append(i);
    }
    candidates += fallback;
    for (int attempt = 0; attempt < candidates.size() && attempt < 16; ++attempt) {
        ++stats.attempts;
        QByteArray bytes;
        if (!archive.readData(static_cast<quint32>(candidates.at(attempt)), bytes))
            continue;
        const QImage image = DdsDecoder::decode(bytes);
        if (!image.isNull() && image.width() > 0 && image.height() > 0) {
            stats.ok = true;
            stats.width = image.width();
            stats.height = image.height();
            stats.entry = archive.entries().at(candidates.at(attempt)).fullPath;
            break;
        }
    }
    return stats;
}

void TestLiveSmoke()
{
    const QString skyrimEsm = ExistingPath(
        QStringLiteral("OPENCK_TEST_SKYRIM_ESM"),
        QStringLiteral("C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content/Data/Skyrim.esm"));
    const QString morrowindEsm = ExistingPath(
        QStringLiteral("OPENCK_TEST_MORROWIND_ESM"),
        QStringLiteral("C:/XboxGames/The Elder Scrolls III- Morrowind (PC)/Content/Morrowind GOTY English/Data Files/Morrowind.esm"));
    if (skyrimEsm.isEmpty() && morrowindEsm.isEmpty()) {
        std::printf("  Live smoke: skipped (no Skyrim.esm or Morrowind.esm found)\n");
        return;
    }

    QTemporaryDir temp;
    CHECK(temp.isValid());
    const double wsStart = WorkingSetMb();

    if (!skyrimEsm.isEmpty()) {
        const QString dataDir = QFileInfo(skyrimEsm).absolutePath();
        const LiveEsmStats esm = SmokeEsm(skyrimEsm, false);
        const LiveNifStats nif = SmokeNifFromBsa(dataDir + QStringLiteral("/Skyrim - Meshes0.bsa"),
                                                 QStringLiteral("WindhelmThrone.nif"),
                                                 temp.filePath(QStringLiteral("skyrim_live.nif")));
        const LiveDdsStats dds = SmokeDdsFromBsa(dataDir + QStringLiteral("/Skyrim - Textures0.bsa"),
                                                 QStringLiteral("bearsymbol.dds"));
        CHECK(esm.ok);
        CHECK(nif.ok);
        CHECK(dds.ok);
        std::printf("  Live Skyrim: esm_ok=%d records=%d cells=%d cell_header=%d | nif_ok=%d shapes=%d verts=%d "
                    "entry='%s' | dds_ok=%d %dx%d entry='%s'\n",
                    esm.ok ? 1 : 0, esm.records, esm.cells, esm.cellHeaderOk ? 1 : 0, nif.ok ? 1 : 0, nif.shapes,
                    nif.vertices, nif.entry.toUtf8().constData(), dds.ok ? 1 : 0, dds.width, dds.height,
                    dds.entry.toUtf8().constData());
    } else {
        std::printf("  Live Skyrim: skipped (Skyrim.esm not found)\n");
    }

    if (!morrowindEsm.isEmpty()) {
        const QString dataDir = QFileInfo(morrowindEsm).absolutePath();
        const LiveEsmStats esm = SmokeEsm(morrowindEsm, true);
        const LiveNifStats nif = SmokeNifFromBsa(dataDir + QStringLiteral("/Morrowind.bsa"),
                                                 QStringLiteral("probe_journeyman_01.nif"),
                                                 temp.filePath(QStringLiteral("morrowind_live.nif")));
        const LiveDdsStats dds = SmokeDdsFromBsa(dataDir + QStringLiteral("/Morrowind.bsa"), QString());
        CHECK(esm.ok);
        CHECK(nif.ok);
        CHECK(dds.ok);
        std::printf("  Live Morrowind: esm_ok=%d records=%d cells=%d cell_header=%d | nif_ok=%d shapes=%d verts=%d "
                    "entry='%s' | dds_ok=%d %dx%d entry='%s'\n",
                    esm.ok ? 1 : 0, esm.records, esm.cells, esm.cellHeaderOk ? 1 : 0, nif.ok ? 1 : 0, nif.shapes,
                    nif.vertices, nif.entry.toUtf8().constData(), dds.ok ? 1 : 0, dds.width, dds.height,
                    dds.entry.toUtf8().constData());
    } else {
        std::printf("  Live Morrowind: skipped (Morrowind.esm not found)\n");
    }

    const double delta = WorkingSetMb() - wsStart;
    if (wsStart > 0.0) {
        CHECK(delta < 1200.0);
        std::printf("  Live smoke: working_set_delta_mb=%.1f\n", delta);
    }
}

} // namespace

int main()
{
    OpenCK::Logging::Logger::instance().setMinLevel(OpenCK::Logging::LogLevel::Error);
    std::printf("Editor <-> Engine parity checks:\n");
    TestDdsBc7Parity();
    TestNifParity();
    TestBsa105Parity();
    TestStarfieldMaterialParity();
    TestStarfieldBtdParity();
    TestLiveSmoke();

    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
