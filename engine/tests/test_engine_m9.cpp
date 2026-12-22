// Standalone M9 test (no QtTest): lazy file-backed BSA extraction, single-cell TES3 spawning,
// NetImmerse 4.0.0.2 helper blocks, DXT texture decode, TES3 door teleports and licensed
// Morrowind smoke coverage.
#include "game/GameSession.hpp"
#include "io/BsaReader.hpp"
#include "io/EsmReader.hpp"
#include "io/NifReader.hpp"
#include "render/GameWorld.hpp"
#include "render/ImageLoader.hpp"
#include "security/OwnershipGuard.hpp"
#include "PhysicsWorld.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

using namespace openck;

namespace {

int g_failures = 0;
int g_checks = 0;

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
        if (!(std::fabs(a_ - e_) <= double(tol))) {                                                                    \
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
    void Append(const Bytes &other) { b.insert(b.end(), other.b.begin(), other.b.end()); }
    void Zeros(size_t n) { b.insert(b.end(), n, 0); }
};

bool WriteBytes(const std::filesystem::path &path, const std::vector<uint8_t> &bytes)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(out);
}

// ---- TES3 ESM fixture helpers -------------------------------------------------

void AddTes3Sub(Bytes &record, const char *tag, const Bytes &payload)
{
    record.Str(std::string(tag, 4));
    record.U32(static_cast<uint32_t>(payload.b.size()));
    record.Append(payload);
}

void AddTes3Record(Bytes &out, const char *tag, const Bytes &payload)
{
    out.Str(std::string(tag, 4));
    out.U32(static_cast<uint32_t>(payload.b.size()));
    out.U32(0);
    out.U32(0);
    out.Append(payload);
}

void AppendTes3Header(Bytes &out)
{
    Bytes payload;
    Bytes hedr;
    hedr.F32(1.2f);
    hedr.U32(1);
    hedr.U32(0);
    AddTes3Sub(payload, "HEDR", hedr);
    AddTes3Record(out, "TES3", payload);
}

void AddTes3Object(Bytes &out, const char *type, const char *editorId, const char *modelPath)
{
    Bytes payload;
    Bytes name;
    name.Str(editorId);
    name.U8(0);
    AddTes3Sub(payload, "NAME", name);
    Bytes modl;
    modl.Str(modelPath);
    modl.U8(0);
    AddTes3Sub(payload, "MODL", modl);
    AddTes3Record(out, type, payload);
}

void AddTes3CellHeader(Bytes &out, const char *editorId, uint32_t flags, int32_t gridX, int32_t gridY, Bytes &cell)
{
    AddTes3Sub(cell, "NAME", [&] {
        Bytes b;
        b.Str(editorId);
        b.U8(0);
        return b;
    }());
    Bytes data;
    data.U32(flags);
    data.I32(gridX);
    data.I32(gridY);
    AddTes3Sub(cell, "DATA", data);
    (void)out;
}

void AddTes3Ref(Bytes &cell, uint32_t refNum, const char *base, float x, float y, float z, float rz, float scale)
{
    Bytes frmr;
    frmr.U32(refNum);
    AddTes3Sub(cell, "FRMR", frmr);
    Bytes name;
    name.Str(base);
    name.U8(0);
    AddTes3Sub(cell, "NAME", name);
    if (scale != 1.0f) {
        Bytes xscl;
        xscl.F32(scale);
        AddTes3Sub(cell, "XSCL", xscl);
    }
    Bytes data;
    data.F32(x);
    data.F32(y);
    data.F32(z);
    data.F32(0.0f);
    data.F32(0.0f);
    data.F32(rz);
    AddTes3Sub(cell, "DATA", data);
}

void AddTes3DoorRef(Bytes &cell, uint32_t refNum, const char *base, float x, float y, float z, float scale,
                    const char *destCell, float dx, float dy, float dz, float drz)
{
    Bytes frmr;
    frmr.U32(refNum);
    AddTes3Sub(cell, "FRMR", frmr);
    Bytes name;
    name.Str(base);
    name.U8(0);
    AddTes3Sub(cell, "NAME", name);
    if (scale != 1.0f) {
        Bytes xscl;
        xscl.F32(scale);
        AddTes3Sub(cell, "XSCL", xscl);
    }
    Bytes data;
    data.F32(x);
    data.F32(y);
    data.F32(z);
    data.F32(0.0f);
    data.F32(0.0f);
    data.F32(0.0f);
    AddTes3Sub(cell, "DATA", data);
    Bytes dodt;
    dodt.F32(dx);
    dodt.F32(dy);
    dodt.F32(dz);
    dodt.F32(0.0f);
    dodt.F32(0.0f);
    dodt.F32(drz);
    AddTes3Sub(cell, "DODT", dodt);
    if (destCell != nullptr && destCell[0] != '\0') {
        Bytes dnam;
        dnam.Str(destCell);
        dnam.U8(0);
        AddTes3Sub(cell, "DNAM", dnam);
    }
}

// ---- TES3 BSA fixture helpers -------------------------------------------------

std::vector<uint8_t> BuildTes3Bsa(const std::vector<std::pair<std::string, std::vector<uint8_t>>> &files)
{
    const uint32_t fileCount = static_cast<uint32_t>(files.size());
    std::vector<uint8_t> nameBuf;
    std::vector<uint32_t> nameOffsets;
    for (const auto &file : files) {
        nameOffsets.push_back(static_cast<uint32_t>(nameBuf.size()));
        nameBuf.insert(nameBuf.end(), file.first.begin(), file.first.end());
        nameBuf.push_back(0);
    }
    const uint32_t dirSize = 12u * fileCount + static_cast<uint32_t>(nameBuf.size());
    Bytes out;
    out.U32(0x00000100u);
    out.U32(dirSize);
    out.U32(fileCount);
    uint32_t relOffset = 0;
    for (const auto &file : files) {
        out.U32(static_cast<uint32_t>(file.second.size()));
        out.U32(relOffset);
        relOffset += static_cast<uint32_t>(file.second.size());
    }
    for (uint32_t off : nameOffsets)
        out.U32(off);
    out.Raw(nameBuf.data(), nameBuf.size());
    for (const auto &file : files) {
        const uint64_t hash = BsaReader::HashPath(file.first);
        out.U32(static_cast<uint32_t>(hash & 0xffffffffu));
        out.U32(static_cast<uint32_t>(hash >> 32));
    }
    for (const auto &file : files)
        out.Raw(file.second.data(), file.second.size());
    return out.b;
}

// ---- NetImmerse 4.0.0.2 fixture helpers ---------------------------------------

void AddNif4String(Bytes &out, const std::string &s)
{
    out.U32(static_cast<uint32_t>(s.size()));
    out.Str(s);
}

void AddNif4ObjectNet(Bytes &b, const char *name, int32_t extra = -1, int32_t controller = -1)
{
    AddNif4String(b, name);
    b.I32(extra);
    b.I32(controller);
}

void AddNif4AVObject(Bytes &b, const std::vector<int32_t> &properties)
{
    b.U16(0); // flags
    b.F32(0);
    b.F32(0);
    b.F32(0);
    const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    for (float v : identity)
        b.F32(v);
    b.F32(1.0f); // scale
    b.F32(0);
    b.F32(0);
    b.F32(0); // velocity
    b.U32(static_cast<uint32_t>(properties.size()));
    for (int32_t ref : properties)
        b.I32(ref);
    b.I32(0); // has bounding volume (4-byte old bool)
}

void AddNif4TimeController(Bytes &b)
{
    b.I32(-1); // next controller
    b.U16(8);  // active
    b.F32(1.0f);
    b.F32(0.0f);
    b.F32(0.0f);
    b.F32(1.0f);
    b.I32(-1); // target
}

void AddNif4EmptyKeyGroup(Bytes &b) { b.U32(0); }

void AddNif4GeometryData(Bytes &b, uint16_t numVertices, const std::vector<float> &positions,
                         const std::vector<float> &normals, uint16_t dataFlags, const std::vector<float> &uvs)
{
    b.U16(numVertices);
    b.I32(1); // has vertices
    for (float v : positions)
        b.F32(v);
    b.I32(normals.empty() ? 0 : 1);
    for (float v : normals)
        b.F32(v);
    b.F32(0);
    b.F32(0);
    b.F32(0);
    b.F32(10.0f); // bounding sphere
    b.I32(0);     // no colors
    b.U16(dataFlags);
    b.I32(uvs.empty() ? 0 : 1);
    for (float v : uvs)
        b.F32(v);
}

std::vector<uint8_t> BuildQuadNif4()
{
    Bytes out;
    out.Str("NetImmerse File Format, Version 4.0.0.2\n");
    out.U32(0x04000002u);
    out.U32(3); // records: data, node, shape

    {
        Bytes data;
        const float verts[12] = {-100, -100, 0, 100, -100, 0, 100, 100, 0, -100, 100, 0};
        const float normals[12] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
        const float uvs[8] = {0, 0, 1, 0, 1, 1, 0, 1};
        AddNif4GeometryData(data, 4, std::vector<float>(verts, verts + 12), std::vector<float>(normals, normals + 12), 1,
                            std::vector<float>(uvs, uvs + 8));
        data.U16(2);    // triangles
        data.U32(6);    // indices
        const uint16_t idx[6] = {0, 1, 2, 0, 2, 3};
        for (uint16_t i : idx)
            data.U16(i);
        data.U16(0); // match groups
        AddNif4String(out, "NiTriShapeData");
        out.Append(data);
    }
    {
        Bytes node;
        AddNif4ObjectNet(node, "TestRoot");
        AddNif4AVObject(node, {});
        node.U32(1);
        node.I32(2); // child shape (block 2)
        node.U32(0); // effects
        AddNif4String(out, "NiNode");
        out.Append(node);
    }
    {
        Bytes shape;
        AddNif4ObjectNet(shape, "TestShape");
        AddNif4AVObject(shape, {});
        shape.I32(0);  // data
        shape.I32(-1); // skin
        AddNif4String(out, "NiTriShape");
        out.Append(shape);
    }
    out.U32(1); // roots
    out.I32(1);
    return out.b;
}

struct Nif4Builder {
    std::vector<std::pair<std::string, Bytes>> blocks;

    uint32_t Add(const char *type, const Bytes &payload)
    {
        blocks.push_back({type, payload});
        return static_cast<uint32_t>(blocks.size() - 1);
    }

    uint32_t AddNode(const char *type, const char *name, const std::vector<int32_t> &properties,
                     const std::vector<int32_t> &children, int32_t extra = -1, int32_t controller = -1,
                     int32_t switchIndex = -1)
    {
        Bytes b;
        AddNif4ObjectNet(b, name, extra, controller);
        AddNif4AVObject(b, properties);
        b.U32(static_cast<uint32_t>(children.size()));
        for (int32_t child : children)
            b.I32(child);
        b.U32(0); // effects
        if (switchIndex >= 0)
            b.U32(static_cast<uint32_t>(switchIndex));
        return Add(type, b);
    }

    uint32_t AddShape(const char *type, const char *name, const std::vector<int32_t> &properties, int32_t dataRef,
                      int32_t skinRef, int32_t controllerRef = -1)
    {
        Bytes b;
        AddNif4ObjectNet(b, name, -1, controllerRef);
        AddNif4AVObject(b, properties);
        b.I32(dataRef);
        b.I32(skinRef);
        return Add(type, b);
    }

    uint32_t AddTriShapeData(const std::vector<float> &verts, const std::vector<float> &normals,
                             const std::vector<float> &uvs, const std::vector<uint16_t> &indices)
    {
        Bytes b;
        AddNif4GeometryData(b, static_cast<uint16_t>(verts.size() / 3), verts, normals, 1, uvs);
        const uint16_t numTriangles = static_cast<uint16_t>(indices.size() / 3);
        b.U16(numTriangles);
        b.U32(static_cast<uint32_t>(indices.size()));
        for (uint16_t idx : indices)
            b.U16(idx);
        b.U16(0);
        return Add("NiTriShapeData", b);
    }

    uint32_t AddTriStripsData(const std::vector<float> &verts, const std::vector<float> &normals,
                              const std::vector<float> &uvs, const std::vector<std::vector<uint16_t>> &strips)
    {
        Bytes b;
        AddNif4GeometryData(b, static_cast<uint16_t>(verts.size() / 3), verts, normals, 1, uvs);
        uint32_t triangles = 0;
        for (const auto &strip : strips)
            triangles += strip.size() >= 3 ? static_cast<uint32_t>(strip.size() - 2) : 0;
        b.U16(static_cast<uint16_t>(triangles));
        b.U16(static_cast<uint16_t>(strips.size()));
        for (const auto &strip : strips)
            b.U16(static_cast<uint16_t>(strip.size()));
        for (const auto &strip : strips)
            for (uint16_t idx : strip)
                b.U16(idx);
        return Add("NiTriStripsData", b);
    }

    std::vector<uint8_t> Build(uint32_t rootIndex) const
    {
        Bytes out;
        out.Str("NetImmerse File Format, Version 4.0.0.2\n");
        out.U32(0x04000002u);
        out.U32(static_cast<uint32_t>(blocks.size()));
        for (const auto &block : blocks) {
            AddNif4String(out, block.first);
            out.Append(block.second);
        }
        out.U32(1);
        out.I32(static_cast<int32_t>(rootIndex));
        return out.b;
    }
};

std::vector<uint8_t> BuildNetImmerse4HelperNif()
{
    Nif4Builder nif;

    // Visible triangle with texture inherited from the root node and a skin instance (bind pose).
    const std::vector<float> triVerts = {0, 0, 0, 100, 0, 0, 0, 100, 0};
    const std::vector<float> triNormals = {0, 0, 1, 0, 0, 1, 0, 0, 1};
    const std::vector<float> triUvs = {0, 0, 1, 0, 0, 1};
    const uint32_t visibleData = nif.AddTriShapeData(triVerts, triNormals, triUvs, {0, 1, 2});
    const uint32_t collisionData = nif.AddTriShapeData(triVerts, {}, triUvs, {0, 1, 2});
    const uint32_t billboardData = nif.AddTriShapeData(triVerts, triNormals, triUvs, {0, 1, 2});
    const uint32_t switchAData = nif.AddTriShapeData(triVerts, triNormals, triUvs, {0, 1, 2});
    const uint32_t switchBData = nif.AddTriShapeData(triVerts, triNormals, triUvs, {0, 1, 2});

    const std::vector<float> stripVerts = {0, 0, 0, 100, 0, 0, 0, 100, 0, 100, 100, 0};
    const std::vector<float> stripNormals(12, 0.0f);
    const std::vector<float> stripUvs = {0, 0, 1, 0, 0, 1, 1, 1};
    const uint32_t stripsData = nif.AddTriStripsData(stripVerts, stripNormals, stripUvs, {{0, 1, 2, 3}});

    const uint32_t textureRef = nif.Add("NiSourceTexture", [&] {
        Bytes b;
        AddNif4ObjectNet(b, "Tex");
        b.U8(1); // external
        AddNif4String(b, "textures/test.tga");
        b.U32(2);
        b.U32(1);
        b.U32(1);
        b.U8(1); // static
        return b;
    }());
    const uint32_t textureProp = nif.Add("NiTexturingProperty", [&] {
        Bytes b;
        AddNif4ObjectNet(b, "TexProp");
        b.U16(0);
        b.U32(2);
        b.U32(7);
        b.I32(1); // slot 0 enabled
        b.I32(static_cast<int32_t>(textureRef));
        b.U32(3);
        b.U32(2);
        b.U32(0);
        b.Zeros(6);
        for (int i = 1; i < 7; ++i)
            b.I32(0);
        return b;
    }());
    const uint32_t materialProp = nif.Add("NiMaterialProperty", [&] {
        Bytes b;
        AddNif4ObjectNet(b, "Mat");
        b.U16(0);
        b.Zeros(56);
        return b;
    }());
    const uint32_t alphaProp = nif.Add("NiAlphaProperty", [&] {
        Bytes b;
        AddNif4ObjectNet(b, "Alpha");
        b.U16(0x2000);
        b.U8(0);
        return b;
    }());
    const uint32_t zBufferProp = nif.Add("NiZBufferProperty", [&] {
        Bytes b;
        AddNif4ObjectNet(b, "ZBuf");
        b.U16(3);
        return b;
    }());
    const uint32_t vertexColorProp = nif.Add("NiVertexColorProperty", [&] {
        Bytes b;
        AddNif4ObjectNet(b, "VCol");
        b.U16(0);
        b.U32(2);
        b.U32(1);
        return b;
    }());
    const uint32_t shadeProp = nif.Add("NiShadeProperty", [&] {
        Bytes b;
        AddNif4ObjectNet(b, "Shade");
        b.U16(1);
        return b;
    }());

    // Extra data and controller chains attached to the root.
    const uint32_t stringExtra = nif.Add("NiStringExtraData", [&] {
        Bytes b;
        b.I32(-1); // next
        Bytes s;
        AddNif4String(s, "SCPT:test");
        b.U32(static_cast<uint32_t>(s.b.size()));
        b.Append(s);
        return b;
    }());
    const uint32_t textKeys = nif.Add("NiTextKeyExtraData", [&] {
        Bytes b;
        b.I32(-1);
        b.U32(0);
        b.U32(1);
        b.F32(0.0f);
        AddNif4String(b, "start");
        return b;
    }());
    const uint32_t keyframeData = nif.Add("NiKeyframeData", [&] {
        Bytes b;
        b.U32(1); // rotations
        b.U32(1); // linear
        b.F32(0.0f);
        b.F32(1.0f);
        b.F32(0.0f);
        b.F32(0.0f);
        b.F32(0.0f);
        AddNif4EmptyKeyGroup(b); // translations
        AddNif4EmptyKeyGroup(b); // scales
        return b;
    }());
    const uint32_t keyframeController = nif.Add("NiKeyframeController", [&] {
        Bytes b;
        AddNif4TimeController(b);
        b.I32(static_cast<int32_t>(keyframeData));
        return b;
    }());
    const uint32_t visData = nif.Add("NiVisData", [&] {
        Bytes b;
        b.U32(2);
        b.F32(0.0f);
        b.U8(1);
        b.F32(1.0f);
        b.U8(0);
        return b;
    }());
    const uint32_t visController = nif.Add("NiVisController", [&] {
        Bytes b;
        AddNif4TimeController(b);
        b.I32(static_cast<int32_t>(visData));
        return b;
    }());
    const uint32_t uvData = nif.Add("NiUVData", [&] {
        Bytes b;
        for (int i = 0; i < 4; ++i)
            AddNif4EmptyKeyGroup(b);
        return b;
    }());
    const uint32_t uvController = nif.Add("NiUVController", [&] {
        Bytes b;
        AddNif4TimeController(b);
        b.U16(0);
        b.I32(static_cast<int32_t>(uvData));
        return b;
    }());
    const uint32_t morphData = nif.Add("NiMorphData", [&] {
        Bytes b;
        b.U32(1); // morphs
        b.U32(1); // vertices
        b.U8(1);  // relative targets
        b.U32(1); // keys
        b.U32(1); // linear
        b.F32(0.0f);
        b.F32(0.5f);
        b.F32(0.0f);
        b.F32(0.0f);
        b.F32(0.0f);
        return b;
    }());
    const uint32_t morpher = nif.Add("NiGeomMorpherController", [&] {
        Bytes b;
        AddNif4TimeController(b);
        b.I32(static_cast<int32_t>(morphData));
        b.U8(1);
        return b;
    }());
    const uint32_t floatData = nif.Add("NiFloatData", [&] {
        Bytes b;
        b.U32(1);
        b.U32(1);
        b.F32(0.0f);
        b.F32(1.0f);
        return b;
    }());
    const uint32_t alphaController = nif.Add("NiAlphaController", [&] {
        Bytes b;
        AddNif4TimeController(b);
        b.I32(static_cast<int32_t>(floatData));
        return b;
    }());
    const uint32_t posData = nif.Add("NiPosData", [&] {
        Bytes b;
        b.U32(1);
        b.U32(1);
        b.F32(0.0f);
        b.F32(1.0f);
        b.F32(1.0f);
        b.F32(1.0f);
        return b;
    }());
    const uint32_t materialColorController = nif.Add("NiMaterialColorController", [&] {
        Bytes b;
        AddNif4TimeController(b);
        b.I32(static_cast<int32_t>(posData));
        return b;
    }());

    // Skinning blocks referenced by the visible shape.
    const uint32_t skinData = nif.Add("NiSkinData", [&] {
        Bytes b;
        b.F32(1); b.F32(0); b.F32(0);
        b.F32(0); b.F32(1); b.F32(0);
        b.F32(0); b.F32(0); b.F32(1);
        b.F32(0); b.F32(0); b.F32(0);
        b.F32(1.0f); // transform
        b.U32(1);    // bones
        b.I32(-1);   // skin partition ref
        // bone: transform + bounding sphere + 1 weight
        b.F32(1); b.F32(0); b.F32(0);
        b.F32(0); b.F32(1); b.F32(0);
        b.F32(0); b.F32(0); b.F32(1);
        b.F32(0); b.F32(0); b.F32(0);
        b.F32(1.0f);
        b.F32(0); b.F32(0); b.F32(0); b.F32(10.0f);
        b.U16(1);
        b.U16(0);
        b.F32(1.0f);
        return b;
    }());
    const uint32_t skinInstance = nif.Add("NiSkinInstance", [&] {
        Bytes b;
        b.I32(static_cast<int32_t>(skinData));
        b.I32(-1); // skeleton root
        b.U32(1);
        b.I32(-1); // bone
        return b;
    }());

    // Geometry blocks.
    const uint32_t visibleShape = nif.AddShape("NiTriShape", "Visible", {}, static_cast<int32_t>(visibleData),
                                               static_cast<int32_t>(skinInstance));
    const uint32_t collisionShape = nif.AddShape("NiTriShape", "CollisionShape", {},
                                                 static_cast<int32_t>(collisionData), -1);
    const uint32_t collisionNode =
        nif.AddNode("RootCollisionNode", "RootCollisionNode", {}, {static_cast<int32_t>(collisionShape)});
    const uint32_t billboardShape = nif.AddShape("NiTriShape", "BillboardShape", {},
                                                 static_cast<int32_t>(billboardData), -1);
    const uint32_t billboardNode =
        nif.AddNode("NiBillboardNode", "Billboard", {}, {static_cast<int32_t>(billboardShape)});
    const uint32_t animNode = nif.AddNode("NiBSAnimationNode", "AnimNode", {}, {static_cast<int32_t>(billboardNode)});
    const uint32_t switchAShape =
        nif.AddShape("NiTriShape", "SwitchA", {}, static_cast<int32_t>(switchAData), -1);
    const uint32_t switchBShape =
        nif.AddShape("NiTriShape", "SwitchB", {}, static_cast<int32_t>(switchBData), -1);
    const uint32_t switchNode = nif.AddNode("NiSwitchNode", "Switch", {},
                                            {static_cast<int32_t>(switchAShape), static_cast<int32_t>(switchBShape)},
                                            -1, -1, 1);
    const uint32_t stripsShape =
        nif.AddShape("NiTriStrips", "Strips", {}, static_cast<int32_t>(stripsData), -1);

    // Non-geometry helper blocks.
    const uint32_t pointLight = nif.Add("NiPointLight", [&] {
        Bytes b;
        AddNif4ObjectNet(b, "Light");
        AddNif4AVObject(b, {});
        b.U32(0); // affected nodes
        b.Zeros(52);
        return b;
    }());
    const uint32_t textureEffect = nif.Add("NiTextureEffect", [&] {
        Bytes b;
        AddNif4ObjectNet(b, "TexEffect");
        AddNif4AVObject(b, {});
        b.U32(0); // affected nodes
        b.Zeros(36 + 12); // projection matrix + translation
        b.U32(0); b.U32(0); b.U32(0); b.U32(0); // filter/clamp/type/coordgen
        b.I32(-1); // source texture
        b.U8(0);   // enable clip plane
        b.Zeros(16 + 6); // plane + PS2 shorts
        return b;
    }());
    const uint32_t particleData = nif.Add("NiRotatingParticlesData", [&] {
        Bytes b;
        const std::vector<float> pos = {0, 0, 0};
        AddNif4GeometryData(b, 1, pos, {}, 0, {});
        b.U16(1);    // particles
        b.F32(1.0f); // radius
        b.U16(1);    // active
        b.I32(0);    // has sizes
        b.I32(0);    // has rotations
        return b;
    }());
    const uint32_t particleShape =
        nif.AddShape("NiRotatingParticles", "RotParticles", {}, static_cast<int32_t>(particleData), -1);
    const uint32_t particleNode =
        nif.AddNode("NiBSParticleNode", "Particles", {}, {static_cast<int32_t>(particleShape)});
    const uint32_t particleGrowFade = nif.Add("NiParticleGrowFade", [&] {
        Bytes b;
        b.I32(-1);
        b.I32(-1);
        b.F32(0.1f);
        b.F32(0.2f);
        return b;
    }());
    const uint32_t particleController = nif.Add("NiParticleSystemController", [&] {
        Bytes b;
        AddNif4TimeController(b);
        b.Zeros(24); // speed..planar angle variation
        b.Zeros(40); // initial normal/color/size/emit times
        b.U8(0);     // reset particle system
        b.F32(10.0f);
        b.F32(1.0f);
        b.F32(0.0f);
        b.U8(1); b.U8(0); // use birth rate / spawn on death
        b.Zeros(12);      // emitter dimensions
        b.I32(-1);        // emitter
        b.U16(1); b.F32(1.0f); b.U16(1); b.F32(0.0f); b.F32(0.0f);
        b.U16(0); b.U16(0); // particles / valid
        b.I32(-1); // emitter modifier
        b.I32(static_cast<int32_t>(particleGrowFade));
        b.I32(-1); // collider
        b.U8(0);   // static target bound
        return b;
    }());
    const uint32_t colorData = nif.Add("NiColorData", [&] {
        Bytes b;
        b.U32(1);
        b.U32(1);
        b.F32(0.0f);
        b.F32(1); b.F32(1); b.F32(1); b.F32(1);
        return b;
    }());

    const std::vector<int32_t> rootProps = {
        static_cast<int32_t>(textureProp), static_cast<int32_t>(materialProp), static_cast<int32_t>(alphaProp),
        static_cast<int32_t>(zBufferProp), static_cast<int32_t>(vertexColorProp), static_cast<int32_t>(shadeProp)};
    const std::vector<int32_t> rootChildren = {
        static_cast<int32_t>(visibleShape), static_cast<int32_t>(collisionNode), static_cast<int32_t>(animNode),
        static_cast<int32_t>(switchNode),   static_cast<int32_t>(stripsShape),  static_cast<int32_t>(pointLight),
        static_cast<int32_t>(textureEffect), static_cast<int32_t>(particleNode), static_cast<int32_t>(particleController),
        static_cast<int32_t>(morpher),      static_cast<int32_t>(alphaController),
        static_cast<int32_t>(materialColorController), static_cast<int32_t>(uvController),
        static_cast<int32_t>(visController), static_cast<int32_t>(textKeys), static_cast<int32_t>(colorData)};
    const uint32_t root = nif.AddNode("NiNode", "Root", rootProps, rootChildren, static_cast<int32_t>(stringExtra),
                                      static_cast<int32_t>(keyframeController));
    return nif.Build(root);
}

std::vector<uint8_t> BuildSkinnedMorphNif()
{
    Nif4Builder nif;
    const std::vector<float> verts = {0, 0, 0, 100, 0, 0, 0, 100, 0};
    const std::vector<float> normals = {0, 0, 1, 0, 0, 1, 0, 0, 1};
    const std::vector<float> uvs = {0, 0, 1, 0, 0, 1};
    const uint32_t data = nif.AddTriShapeData(verts, normals, uvs, {0, 1, 2});
    const uint32_t morphData = nif.Add("NiMorphData", [&] {
        Bytes b;
        b.U32(1); // morphs
        b.U32(3); // vertices
        b.U8(1);  // relative
        b.U32(1); // keys
        b.U32(1); // linear
        b.F32(0.0f);
        b.F32(1.0f);
        b.F32(0.0f); b.F32(0.0f); b.F32(0.0f);
        b.F32(0.0f); b.F32(0.0f); b.F32(0.0f);
        b.F32(0.0f); b.F32(0.0f); b.F32(50.0f);
        return b;
    }());
    const uint32_t morpher = nif.Add("NiGeomMorpherController", [&] {
        Bytes b;
        AddNif4TimeController(b);
        b.I32(static_cast<int32_t>(morphData));
        b.U8(1);
        return b;
    }());
    const uint32_t bone = nif.AddNode("NiNode", "Bone", {}, {});
    const uint32_t skinData = nif.Add("NiSkinData", [&] {
        Bytes b;
        for (float v : {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f})
            b.F32(v);
        b.U32(1);
        b.I32(-1);
        for (float v : {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f})
            b.F32(v);
        b.F32(0.0f); b.F32(0.0f); b.F32(0.0f); b.F32(10.0f);
        b.U16(3);
        for (uint16_t i = 0; i < 3; ++i) {
            b.U16(i);
            b.F32(1.0f);
        }
        return b;
    }());
    const uint32_t skinInstance = nif.Add("NiSkinInstance", [&] {
        Bytes b;
        b.I32(static_cast<int32_t>(skinData));
        b.I32(-1);
        b.U32(1);
        b.I32(static_cast<int32_t>(bone));
        return b;
    }());
    const uint32_t shape =
        nif.AddShape("NiTriShape", "SkinnedMorph", {}, static_cast<int32_t>(data),
                     static_cast<int32_t>(skinInstance), static_cast<int32_t>(morpher));
    const uint32_t root = nif.AddNode("NiNode", "Root", {},
                                      {static_cast<int32_t>(shape), static_cast<int32_t>(bone)});
    return nif.Build(root);
}

// ---- DDS fixture helpers ------------------------------------------------------

std::vector<uint8_t> BuildDdsHeader(uint32_t width, uint32_t height, uint32_t pfFlags, uint32_t fourCC)
{
    Bytes dds;
    dds.Str("DDS ");
    dds.U32(124);       // header size
    dds.U32(0x00081007); // flags
    dds.U32(height);    // height
    dds.U32(width);     // width
    dds.U32(0);         // pitch
    dds.U32(0);         // depth
    dds.U32(1);         // mipmap count
    dds.Zeros(44);      // reserved
    dds.U32(32);        // pixel format size
    dds.U32(pfFlags);
    dds.U32(fourCC);
    dds.Zeros(20);      // bit count + 4 masks
    dds.Zeros(20);      // caps x4 + reserved2
    return dds.b;
}

// ---- Tests --------------------------------------------------------------------

void TestLazyBsa(const std::filesystem::path &tempDir)
{
    std::vector<uint8_t> big(4u * 1024u * 1024u, 0xAB);
    std::vector<uint8_t> small = {'O', 'R', 'I', 'G', 'I', 'N', 'A', 'L', '_', 'P', 'A', 'Y', 'L', 'O', 'A', 'D'};
    const std::vector<uint8_t> archive = BuildTes3Bsa({
        {"meshes\\test\\small.nif", small},
        {"meshes\\test\\big.bin", big},
    });
    const std::filesystem::path path = tempDir / "lazy.bsa";
    CHECK(WriteBytes(path, archive));

    BsaReader bsa;
    std::string error;
    CHECK(bsa.LoadFile(path.u8string(), &error));
    CHECK(bsa.IsLoaded());
    CHECK(bsa.EntryCount() == 2);
    CHECK(bsa.Contains("MESHES\\TEST\\SMALL.NIF"));
    CHECK(bsa.Contains("meshes/test/big.bin"));
    std::vector<uint8_t> extracted;
    CHECK(bsa.Extract("meshes/test/small.nif", extracted, &error));
    CHECK(extracted == small);
    CHECK(bsa.Extract("meshes/test/big.bin", extracted, &error));
    CHECK(extracted.size() == big.size());
    CHECK(extracted.front() == 0xAB && extracted.back() == 0xAB);

    // Overwrite the small payload on disk after LoadFile(): Extract() must observe the new bytes,
    // proving the archive payload is not cached in memory during LoadFile().
    std::vector<uint8_t> onDisk = archive;
    const std::string original("ORIGINAL_PAYLOAD");
    const std::string modified("MODIFIED_PAYLOAD");
    const auto it = std::search(onDisk.begin(), onDisk.end(), original.begin(), original.end());
    CHECK(it != onDisk.end());
    if (it != onDisk.end())
        std::copy(modified.begin(), modified.end(), it);
    CHECK(WriteBytes(path, onDisk));
    error.clear();
    CHECK(bsa.Extract("meshes/test/small.nif", extracted, &error));
    CHECK(std::string(extracted.begin(), extracted.end()) == modified);
    std::printf("Lazy BSA: entries=%zu fileBacked=ok big=%zu smallPatchedOnDisk=ok\n", bsa.EntryCount(), big.size());
}

void TestSingleCellSpawn(const std::filesystem::path &tempDir)
{
    const std::filesystem::path dataDir = tempDir / "single_cell";
    const std::vector<uint8_t> quadNif = BuildQuadNif4();
    CHECK(WriteBytes(dataDir / "meshes" / "test" / "floor_a.nif", quadNif));
    CHECK(WriteBytes(dataDir / "meshes" / "test" / "floor_b.nif", quadNif));

    Bytes esm;
    AppendTes3Header(esm);
    AddTes3Object(esm, "STAT", "FloorA", "meshes\\test\\floor_a.nif");
    AddTes3Object(esm, "STAT", "FloorB", "meshes\\test\\floor_b.nif");
    {
        Bytes cell;
        AddTes3CellHeader(esm, "CellA", 1, 0, 0, cell);
        AddTes3Ref(cell, 1, "FloorA", 0, 0, 0, 0, 1.0f);
        AddTes3Ref(cell, 2, "FloorA", 300, 0, 0, 0, 1.0f);
        AddTes3Record(esm, "CELL", cell);
    }
    {
        Bytes cell;
        AddTes3CellHeader(esm, "CellB", 1, 0, 0, cell);
        AddTes3Ref(cell, 1, "FloorB", 1000, 0, 0, 0, 1.0f);
        AddTes3Record(esm, "CELL", cell);
    }
    {
        Bytes cell;
        AddTes3CellHeader(esm, "CellC", 1, 0, 0, cell);
        AddTes3Ref(cell, 1, "FloorA", 2000, 0, 0, 0, 1.0f);
        AddTes3Ref(cell, 2, "FloorA", 2300, 0, 0, 0, 1.0f);
        AddTes3Ref(cell, 3, "FloorA", 2600, 0, 0, 0, 1.0f);
        AddTes3Record(esm, "CELL", cell);
    }
    const std::filesystem::path esmPath = dataDir / "single.esm";
    CHECK(WriteBytes(esmPath, esm.b));

    GameWorld world;
    std::string error;
    const bool loaded = LoadGameWorld(esmPath.u8string(), world, error, "CellB");
    CHECK(loaded);
    if (!loaded)
        std::fprintf(stderr, "single-cell load error: %s\n", error.c_str());
    CHECK(world.esm.cells.size() == 3);
    CHECK(world.cell.editorId == "CellB");
    CHECK(world.esmRefCount == 1);
    CHECK(world.resolvedRefCount == 1);
    CHECK(world.skippedRefCount == 0);
    CHECK(world.cell.instances.size() == 1);
    CHECK(world.models.size() == 1); // only the active cell's NIF was loaded
    if (!world.models.empty())
        CHECK(world.models[0].relativePath.find("floor_b") != std::string::npos);
    CHECK(world.staticBodies == 1);
    CHECK(world.dynamicBodies == 0);
    CHECK(VerifyCellPlayer(world, error));
    if (!error.empty())
        std::fprintf(stderr, "single-cell verify error: %s\n", error.c_str());
    const CharacterState st = world.physics.GetCharacterState(world.player);
    CHECK(st.onGround);
    CHECK_NEAR(st.position.x, 10.0, 0.2);
    CHECK_NEAR(st.position.z, 0.0, 0.2);
    // CellA/CellC refs did not spawn in Jolt.
    CHECK(!world.physics.CastRay({0.0f, 1.0f, 0.0f}, {0.0f, -3.0f, 0.0f}).hit);
    CHECK(!world.physics.CastRay({20.0f, 1.0f, 0.0f}, {0.0f, -3.0f, 0.0f}).hit);
    CHECK(world.physics.CastRay({10.0f, 1.0f, 0.0f}, {0.0f, -3.0f, 0.0f}).hit);
    std::printf("Single-cell TES3: cells=3 active='%s' refs=1 instances=1 jolt_static=%zu models=%zu spawn=(%.2f,%.2f,%.2f)\n",
                world.cell.editorId.c_str(), world.staticBodies, world.models.size(), st.position.x, st.position.y,
                st.position.z);

    GameWorld cellA;
    error.clear();
    CHECK(LoadGameWorld(esmPath.u8string(), cellA, error, "CellA"));
    CHECK(cellA.cell.editorId == "CellA");
    CHECK(cellA.esmRefCount == 2 && cellA.cell.instances.size() == 2 && cellA.staticBodies == 2);
    GameWorld cellC;
    error.clear();
    CHECK(LoadGameWorld(esmPath.u8string(), cellC, error, "CellC"));
    CHECK(cellC.esmRefCount == 3 && cellC.cell.instances.size() == 3 && cellC.staticBodies == 3);
}

void TestNetImmerse4Helpers(const std::filesystem::path &tempDir)
{
    const std::vector<uint8_t> bytes = BuildNetImmerse4HelperNif();
    NifModel model;
    std::string error;
    const bool parsed = NifReader::Parse(bytes.data(), bytes.size(), model, error);
    CHECK(parsed);
    if (!parsed)
        std::fprintf(stderr, "helper NIF parse error: %s\n", error.c_str());
    CHECK(model.nifVersion == 0x04000002u);
    CHECK(model.rootName == "Root");
    CHECK(model.shapeCount == 4);
    CHECK(model.vertexCount == 13);
    CHECK(model.triangleCount == 5);
    CHECK(model.shapes.size() == 4);
    bool hasVisible = false, hasBillboard = false, hasSwitchB = false, hasStrips = false;
    bool hasCollision = false, hasSwitchA = false;
    for (const NifShape &shape : model.shapes) {
        if (shape.name == "Visible") {
            hasVisible = true;
            CHECK(shape.diffuseTexture == "textures/test.tga");
            CHECK(shape.indexCount == 3);
        }
        if (shape.name == "BillboardShape") hasBillboard = true;
        if (shape.name == "SwitchB") hasSwitchB = true;
        if (shape.name == "Strips") {
            hasStrips = true;
            CHECK(shape.indexCount == 6);
        }
        if (shape.name == "CollisionShape") hasCollision = true;
        if (shape.name == "SwitchA") hasSwitchA = true;
    }
    CHECK(hasVisible && hasBillboard && hasSwitchB && hasStrips);
    CHECK(!hasCollision);
    CHECK(!hasSwitchA);

    NifModel truncated;
    error.clear();
    CHECK(!NifReader::Parse(bytes.data(), bytes.size() / 2, truncated, error));
    CHECK(!error.empty());

    const std::filesystem::path nifPath = tempDir / "helper_blocks.nif";
    CHECK(WriteBytes(nifPath, bytes));
    NifModel loaded;
    error.clear();
    CHECK(NifReader::LoadFile(nifPath.u8string(), loaded, error));
    CHECK(loaded.shapeCount == 4);
    std::printf("NetImmerse 4 helpers: blocks=%u shapes=%u verts=%u tris=%u rootCollisionSkipped=ok "
                "switchSelected=1 strips=2tri texture='%s'\n",
                model.blockCount, model.shapeCount, model.vertexCount, model.triangleCount,
                model.shapes.empty() ? "" : model.shapes[0].diffuseTexture.c_str());

    // Skinned shapes keep morph targets and derive per-target normal deltas.
    {
        const std::vector<uint8_t> skinnedBytes = BuildSkinnedMorphNif();
        NifModel skinned;
        error.clear();
        const bool skinnedOk = NifReader::Parse(skinnedBytes.data(), skinnedBytes.size(), skinned, error);
        CHECK(skinnedOk);
        if (!skinnedOk)
            std::fprintf(stderr, "skinned morph NIF parse error: %s\n", error.c_str());
        CHECK(skinned.shapeCount == 1);
        CHECK(skinned.shapes.size() == 1);
        CHECK(skinned.shapeSkins.size() == 1);
        CHECK(skinned.morphSets.size() == 1);
        if (!skinned.shapes.empty() && !skinned.morphSets.empty() && !skinned.morphSets[0].targets.empty()) {
            const NifShape &skinnedShape = skinned.shapes.front();
            CHECK(skinnedShape.skinIndex == 0);
            CHECK(skinnedShape.morphIndex == 0);
            const NifMorphTarget &target = skinned.morphSets[0].targets.front();
            CHECK(target.keys.size() == 1);
            CHECK(target.vertices.size() == 9);
            CHECK(target.normals.size() == 9);
            float maxNormalDelta = 0.0f;
            for (float d : target.normals)
                maxNormalDelta = std::max(maxNormalDelta, std::fabs(d));
            CHECK(maxNormalDelta > 1.0e-4f);
            bool targetNormalsUnit = true;
            for (size_t vi = 0; vi < 3 && skinnedShape.firstVertex + vi < skinned.vertices.size(); ++vi) {
                const NifVertex &base = skinned.vertices[skinnedShape.firstVertex + vi];
                const float nx = base.nx + target.normals[vi * 3u];
                const float ny = base.ny + target.normals[vi * 3u + 1u];
                const float nz = base.nz + target.normals[vi * 3u + 2u];
                if (std::fabs(std::sqrt(nx * nx + ny * ny + nz * nz) - 1.0f) > 1.0e-2f)
                    targetNormalsUnit = false;
            }
            CHECK(targetNormalsUnit);
        }
        std::printf("NetImmerse 4 skinned morph: skin=1 morph=1 normals=target-derived\n");
    }
}

void TestDxtDecode()
{
    std::string error;
    RgbaImage image;

    // DXT1 4x4 solid red (c0 == c1 -> 3-color mode, index 0 = red).
    {
        std::vector<uint8_t> dds = BuildDdsHeader(4, 4, 0x4, 0x31545844u);
        Bytes block;
        block.U16(0xF800); // red
        block.U16(0xF800);
        block.U32(0);
        dds.insert(dds.end(), block.b.begin(), block.b.end());
        error.clear();
        CHECK(DecodeTextureMemory(dds.data(), dds.size(), image, error));
        CHECK(image.width == 4 && image.height == 4);
        if (image.pixels.size() >= 4) {
            CHECK(image.pixels[0] == 255 && image.pixels[1] == 0 && image.pixels[2] == 0 &&
                  image.pixels[3] == 255);
            CHECK(image.pixels[(3 * 4 + 3) * 4 + 0] == 255);
        }
    }
    // DXT3 4x4 white with explicit alpha nibbles: pixel0 = 0x8 (136), pixel1 = 0xF (255), pixel2 = 0.
    {
        std::vector<uint8_t> dds = BuildDdsHeader(4, 4, 0x4, 0x33545844u);
        Bytes block;
        block.U8(0xF8); // low nibble 0x8 (pixel 0), high nibble 0xF (pixel 1)
        block.Zeros(7);
        block.U16(0xFFFF);
        block.U16(0xFFFF);
        block.U32(0);
        dds.insert(dds.end(), block.b.begin(), block.b.end());
        error.clear();
        CHECK(DecodeTextureMemory(dds.data(), dds.size(), image, error));
        CHECK(image.width == 4 && image.height == 4);
        if (image.pixels.size() >= 12) {
            CHECK(image.pixels[0] == 255 && image.pixels[1] == 255 && image.pixels[2] == 255 &&
                  image.pixels[3] == 136);
            CHECK(image.pixels[4] == 255 && image.pixels[7] == 255);
            CHECK(image.pixels[8] == 255 && image.pixels[11] == 0);
        }
    }
    // DXT5 4x4 green with alpha endpoints a0=200, a1=100 and all indices 0 -> alpha 200.
    {
        std::vector<uint8_t> dds = BuildDdsHeader(4, 4, 0x4, 0x35545844u);
        Bytes block;
        block.U8(200);
        block.U8(100);
        block.Zeros(6);
        block.U16(0x07E0); // green
        block.U16(0x07E0);
        block.U32(0);
        dds.insert(dds.end(), block.b.begin(), block.b.end());
        error.clear();
        CHECK(DecodeTextureMemory(dds.data(), dds.size(), image, error));
        if (image.pixels.size() >= 4)
            CHECK(image.pixels[0] == 0 && image.pixels[1] == 255 && image.pixels[2] == 0 &&
                  image.pixels[3] == 200);
    }
    // Truncated DXT payload is rejected.
    {
        std::vector<uint8_t> dds = BuildDdsHeader(4, 4, 0x4, 0x31545844u);
        dds.push_back(0);
        error.clear();
        CHECK(!DecodeTextureMemory(dds.data(), dds.size(), image, error));
        CHECK(!error.empty());
    }
    std::printf("DDS DXT: DXT1=ok DXT3=ok DXT5=ok truncated=rejected\n");
}

void TestSyntheticDoorTeleport(const std::filesystem::path &tempDir)
{
    const std::filesystem::path dataDir = tempDir / "door_cells";
    const std::vector<uint8_t> quadNif = BuildQuadNif4();
    CHECK(WriteBytes(dataDir / "meshes" / "test" / "floor.nif", quadNif));

    Bytes esm;
    AppendTes3Header(esm);
    AddTes3Object(esm, "STAT", "FloorStat", "meshes\\test\\floor.nif");
    AddTes3Object(esm, "DOOR", "TestDoor", "meshes\\test\\floor.nif");
    {
        Bytes cell;
        AddTes3CellHeader(esm, "TestInterior", 1, 0, 0, cell);
        AddTes3Ref(cell, 1, "FloorStat", 0, 0, 0, 0, 1.0f);
        // DODT-only door to exterior cell (0, 0): destination game (1000, 1000, 50).
        AddTes3DoorRef(cell, 2, "TestDoor", 200, 0, 0, 1.0f, nullptr, 1000, 1000, 50, 0.0f);
        // DNAM door to TestDest: destination game (500, 0, 50).
        AddTes3DoorRef(cell, 3, "TestDoor", 400, 0, 0, 1.0f, "TestDest", 500, 0, 50, 0.0f);
        AddTes3Record(esm, "CELL", cell);
    }
    {
        Bytes cell;
        AddTes3CellHeader(esm, "TestExterior", 0x46, 0, 0, cell);
        AddTes3Ref(cell, 1, "FloorStat", 1000, 1000, 0, 0, 1.0f);
        AddTes3Record(esm, "CELL", cell);
    }
    {
        Bytes cell;
        AddTes3CellHeader(esm, "TestDest", 1, 0, 0, cell);
        AddTes3Ref(cell, 1, "FloorStat", 500, 0, 0, 0, 1.0f);
        AddTes3Record(esm, "CELL", cell);
    }
    const std::filesystem::path esmPath = dataDir / "doors.esm";
    CHECK(WriteBytes(esmPath, esm.b));

    GameSession session;
    std::string error;
    CHECK(session.Initialize(esmPath.u8string(), &error, "TestInterior"));
    if (!error.empty())
        std::fprintf(stderr, "door session init error: %s\n", error.c_str());
    CHECK(session.CellEditorId() == "TestInterior");
    const uint64_t revision0 = session.WorldRevision();

    error.clear();
    CHECK(session.TeleportThroughDoor("TestDoor#2", &error));
    if (!error.empty())
        std::fprintf(stderr, "DODT teleport error: %s\n", error.c_str());
    CHECK(session.CellEditorId() == "TestExterior");
    CHECK(session.WorldRevision() > revision0);
    CHECK(session.World().cell.instances.size() == 1);
    {
        CharacterInput idle;
        for (int i = 0; i < 30; ++i) {
            session.World().physics.SetCharacterInput(session.World().player, idle);
            session.World().physics.StepFixed();
        }
        const CharacterState st = session.World().physics.GetCharacterState(session.World().player);
        CHECK(st.onGround);
        CHECK_NEAR(st.position.x, 10.0, 0.3);
        CHECK_NEAR(st.position.z, -10.0, 0.3);
        CHECK(st.position.y > -0.2 && st.position.y < 0.5);
    }

    // DNAM door from the exterior cell is not present, so go back via a fresh interior session.
    GameSession session2;
    error.clear();
    CHECK(session2.Initialize(esmPath.u8string(), &error, "TestInterior"));
    error.clear();
    CHECK(session2.TeleportThroughDoor("TestDoor#3", &error));
    if (!error.empty())
        std::fprintf(stderr, "DNAM teleport error: %s\n", error.c_str());
    CHECK(session2.CellEditorId() == "TestDest");
    CHECK(session2.World().cell.instances.size() == 1);
    {
        CharacterInput idle;
        for (int i = 0; i < 30; ++i) {
            session2.World().physics.SetCharacterInput(session2.World().player, idle);
            session2.World().physics.StepFixed();
        }
        const CharacterState st = session2.World().physics.GetCharacterState(session2.World().player);
        CHECK(st.onGround);
        CHECK_NEAR(st.position.x, 5.0, 0.3);
    }
    std::printf("TES3 doors: DODT-only grid teleport=TestExterior DNAM teleport=TestDest oldCellUnloaded=ok\n");
}

void TestRealMorrowindSmoke()
{
    const std::vector<OwnershipInstall> installs = OwnershipGuard::ScanLicensedInstalls();
    const OwnershipInstall *mwInstall = nullptr;
    for (const OwnershipInstall &inst : installs) {
        if (inst.game == "Morrowind") {
            mwInstall = &inst;
            break;
        }
    }
    if (mwInstall == nullptr) {
        std::printf("Morrowind M9 smoke: skipped (no licensed local Morrowind install detected)\n");
        return;
    }
    const std::filesystem::path dataDir = std::filesystem::u8path(mwInstall->dataPath);
    const std::filesystem::path realEsm = dataDir / "Morrowind.esm";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(realEsm, ec)) {
        std::printf("Morrowind M9 smoke: skipped (licensed install has no Morrowind.esm)\n");
        return;
    }

    // Single-cell load: Seyda Neen, Census and Excise Office.
    {
        GameWorld world;
        std::string error;
        const bool loaded = LoadGameWorld(realEsm.u8string(), world, error, "Seyda Neen, Census and Excise Office");
        CHECK(loaded);
        if (!loaded)
            std::fprintf(stderr, "real census load error: %s\n", error.c_str());
        if (loaded) {
            CHECK(world.esm.cells.size() >= 2500);
            CHECK(world.esm.objects.size() >= 10000);
            CHECK(world.cell.editorId == "Seyda Neen, Census and Excise Office");
            CHECK(world.esmRefCount > 250);
            CHECK(world.resolvedRefCount > 250);
            CHECK(world.skippedRefCount <= 20);
            CHECK(world.staticBodies + world.dynamicBodies > 200);
            CHECK(world.staticBodies > 50);
            CHECK(world.dynamicBodies > 50);
            CHECK(world.models.size() > 50);
            CHECK(world.bsaArchives.size() >= 3);
            CHECK(world.modelErrors.empty());
            CHECK(VerifyCellPlayer(world, error));
            const CharacterState st = world.physics.GetCharacterState(world.player);
            CHECK(st.onGround);
            CHECK(st.position.y > 0.5f); // above the interior floor, not in the void
            // TES3 XSCL ref scale and Z-up Euler rotation sign are honored; editor markers stay hidden.
            const GameInstance *exitDoor = nullptr;
            const GameInstance *hallDoor = nullptr;
            bool sawNorthMarker = false;
            for (const GameInstance &inst : world.cell.instances) {
                if (inst.baseEditorId == "NorthMarker")
                    sawNorthMarker = true;
                if (inst.baseEditorId == "chargen door exit")
                    exitDoor = &inst;
                if (inst.baseEditorId == "chargen door hall")
                    hallDoor = &inst;
            }
            CHECK(!sawNorthMarker);
            CHECK(exitDoor != nullptr);
            if (exitDoor != nullptr) {
                CHECK_NEAR(exitDoor->scale, 1.2f, 1.0e-3f);
                // 90 degrees about Y before the TES3 sign flip (±0.707); sign product identifies direction.
                CHECK_NEAR(std::fabs(exitDoor->rotation.y), 0.7071068f, 1.0e-3f);
                CHECK(exitDoor->rotation.y * exitDoor->rotation.w < 0.0f);
                CHECK_NEAR(exitDoor->position.z, -9.0852f, 0.02f);
            }
            CHECK(hallDoor != nullptr);
            if (hallDoor != nullptr)
                CHECK_NEAR(hallDoor->scale, 1.02f, 1.0e-3f);
            std::printf("Morrowind census: cells=%zu objects=%zu refs=%zu resolved=%zu skipped=%zu models=%zu "
                        "static=%zu dynamic=%zu bsa=%zu spawn=(%.2f,%.2f,%.2f) grounded=1\n",
                        world.esm.cells.size(), world.esm.objects.size(), world.esmRefCount,
                        world.resolvedRefCount, world.skippedRefCount, world.models.size(), world.staticBodies,
                        world.dynamicBodies, world.bsaArchives.size(), st.position.x, st.position.y, st.position.z);
        }
    }

    // Single-cell load: Seyda Neen exterior.
    {
        GameWorld world;
        std::string error;
        const bool loaded = LoadGameWorld(realEsm.u8string(), world, error, "Seyda Neen");
        CHECK(loaded);
        if (!loaded)
            std::fprintf(stderr, "real Seyda Neen load error: %s\n", error.c_str());
        if (loaded) {
            CHECK(world.cell.editorId == "Seyda Neen");
            CHECK(world.esmRefCount > 300);
            CHECK(world.resolvedRefCount > 290);
            CHECK(world.skippedRefCount <= 20);
            CHECK(world.staticBodies > 280);
            CHECK(world.modelErrors.empty());
            CHECK(VerifyCellPlayer(world, error));
            const CharacterState st = world.physics.GetCharacterState(world.player);
            CHECK(st.onGround);
            CHECK(st.position.y > 0.5f);
            std::printf("Morrowind Seyda Neen: refs=%zu resolved=%zu skipped=%zu models=%zu static=%zu "
                        "spawn=(%.2f,%.2f,%.2f) grounded=1\n",
                        world.esmRefCount, world.resolvedRefCount, world.skippedRefCount, world.models.size(),
                        world.staticBodies, st.position.x, st.position.y, st.position.z);
        }
    }

    // Real door teleports through GameSession: DODT-only interior -> exterior, then DNAM exterior -> interior.
    {
        GameSession session;
        std::string error;
        CHECK(session.Initialize(realEsm.u8string(), &error, "Seyda Neen, Census and Excise Office"));
        if (!error.empty())
            std::fprintf(stderr, "real session init error: %s\n", error.c_str());
        if (session.IsInitialized()) {
            const EsmCell *census = session.World().esm.FindCell("Seyda Neen, Census and Excise Office");
            std::string dodtDoor;
            if (census != nullptr) {
                for (const EsmRef &ref : census->refs) {
                    if (ref.hasXtel && ref.xtelCellEditorId.empty() && ref.xtelDoorRef == 0) {
                        dodtDoor = ref.editorId;
                        break;
                    }
                }
            }
            CHECK(!dodtDoor.empty());
            error.clear();
            const bool teleported = !dodtDoor.empty() && session.TeleportThroughDoor(dodtDoor, &error);
            CHECK(teleported);
            if (!teleported)
                std::fprintf(stderr, "real DODT teleport error: %s\n", error.c_str());
            if (teleported) {
                CHECK(session.CellEditorId() == "Seyda Neen");
                CharacterInput idle;
                for (int i = 0; i < 30; ++i) {
                    session.World().physics.SetCharacterInput(session.World().player, idle);
                    session.World().physics.StepFixed();
                }
                const CharacterState st = session.World().physics.GetCharacterState(session.World().player);
                CHECK(st.onGround);
                CHECK(st.position.y > 0.5f);
                std::printf("Morrowind teleport: '%s' -> cell '%s' spawn=(%.2f,%.2f,%.2f) grounded=1\n",
                            dodtDoor.c_str(), session.CellEditorId().c_str(), st.position.x, st.position.y,
                            st.position.z);
            }

            if (session.CellEditorId() == "Seyda Neen") {
                const EsmCell *ext = session.World().esm.FindCell("Seyda Neen");
                std::string dnamDoor;
                if (ext != nullptr) {
                    for (const EsmRef &ref : ext->refs) {
                        if (ref.hasXtel && !ref.xtelCellEditorId.empty()) {
                            dnamDoor = ref.editorId;
                            break;
                        }
                    }
                }
                CHECK(!dnamDoor.empty());
                error.clear();
                const bool back = !dnamDoor.empty() && session.TeleportThroughDoor(dnamDoor, &error);
                CHECK(back);
                if (!back)
                    std::fprintf(stderr, "real DNAM teleport error: %s\n", error.c_str());
                if (back) {
                    CHECK(session.CellEditorId() != "Seyda Neen");
                    CHECK(session.World().cell.editorId == session.CellEditorId());
                    CharacterInput idle;
                    for (int i = 0; i < 30; ++i) {
                        session.World().physics.SetCharacterInput(session.World().player, idle);
                        session.World().physics.StepFixed();
                    }
                    const CharacterState st = session.World().physics.GetCharacterState(session.World().player);
                    CHECK(st.onGround);
                    std::printf("Morrowind teleport: '%s' -> cell '%s' spawn=(%.2f,%.2f,%.2f) grounded=1\n",
                                dnamDoor.c_str(), session.CellEditorId().c_str(), st.position.x, st.position.y,
                                st.position.z);
                }
            }
        }
    }

    // Real CharGen flow: spawn in the interview room, finish the interview, take papers,
    // guard unlocks the hall door, and activating the exit load door teleports outside.
    {
        GameSession flow;
        std::string flowError;
        CHECK(flow.Initialize(realEsm.u8string(), &flowError, "Seyda Neen, Census and Excise Office"));
        if (flow.IsInitialized()) {
            auto findInst = [&](const char *base) -> GameInstance * {
                for (GameInstance &inst : flow.World().cell.instances) {
                    if (inst.baseEditorId == base)
                        return &inst;
                }
                return nullptr;
            };
            auto aimAt = [&](Vec3 feet, Vec3 target) {
                flow.SetPlayerPosition(feet);
                const Vec3 eye{feet.x, feet.y + 1.5f * flow.PlayerScale(), feet.z};
                const float dx = target.x - eye.x, dy = target.y - eye.y, dz = target.z - eye.z;
                const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
                flow.SetPlayerAim(std::atan2(dx / len, -dz / len), std::asin(dy / len));
            };
            const Vec3 spawn = flow.PlayerPosition();
            CHECK(std::fabs(spawn.x + 0.48f) < 0.2f);
            CHECK(spawn.z > 0.8f && spawn.z < 2.0f);
            GameInstance *paper = findInst("chargen statssheet");
            GameInstance *socucius = findInst("chargen class");
            GameInstance *guard = findInst("chargen door guard");
            GameInstance *hallDoor = findInst("chargen door hall");
            GameInstance *exitDoor = findInst("chargen door exit");
            CHECK(paper != nullptr && socucius != nullptr && guard != nullptr && hallDoor != nullptr &&
                  exitDoor != nullptr);
            if (paper != nullptr && socucius != nullptr && guard != nullptr && hallDoor != nullptr &&
                exitDoor != nullptr) {
                flow.SetPlayerPosition(
                    {socucius->position.x - 0.5f, socucius->position.y, socucius->position.z});
                bool papersEnabled = false;
                for (int i = 0; i < 400; ++i) {
                    if (flow.MessageBoxOpen())
                        flow.DismissMessageBox();
                    const int menu = static_cast<int>(flow.ActiveChargenMenu());
                    if (menu == 1 || menu == 2 || menu == 3) {
                        const std::vector<std::string> choices = flow.ChargenMenuChoices();
                        if (!choices.empty())
                            flow.ConfirmChargenMenu(choices.front());
                    } else if (menu != 0) {
                        flow.ConfirmChargenMenu();
                    }
                    flow.Update(0.1f);
                    if (!paper->disabled && flow.ActiveChargenMenu() == ChargenMenu::None &&
                        !flow.MessageBoxOpen() && flow.PlayerMovementEnabled()) {
                        papersEnabled = true;
                        break;
                    }
                }
                CHECK(papersEnabled);
                if (papersEnabled) {
                    aimAt({paper->position.x - 0.6f, paper->position.y, paper->position.z + 0.2f},
                          {paper->position.x, paper->position.y + 0.05f, paper->position.z});
                    CHECK(flow.Interact());
                    CHECK(flow.ItemCount("CharGen StatsSheet") == 1);
                    if (flow.MessageBoxOpen())
                        flow.DismissMessageBox();
                    flow.SetPlayerPosition(
                        {guard->position.x - 0.5f, guard->position.y, guard->position.z});
                    bool guardUnlocked = false;
                    for (int i = 0; i < 100 && !guardUnlocked; ++i) {
                        if (flow.MessageBoxOpen())
                            flow.DismissMessageBox();
                        flow.Update(0.1f);
                        guardUnlocked = flow.LastMessage().find("next building") != std::string::npos;
                    }
                    CHECK(guardUnlocked);
                    aimAt({hallDoor->position.x, hallDoor->position.y, hallDoor->position.z + 0.7f},
                          {hallDoor->position.x, hallDoor->position.y + 0.8f, hallDoor->position.z});
                    CHECK(flow.Interact());
                    const Vec3 exitPos = exitDoor->position;
                    aimAt({exitPos.x - 0.9f, 1.92f, exitPos.z}, exitPos);
                    CHECK(flow.Interact());
                    CHECK(flow.CellEditorId() == "Seyda Neen, Census and Excise Office");
                    for (int i = 0; i < 8 && flow.CellEditorId() == "Seyda Neen, Census and Excise Office"; ++i)
                        flow.Update(0.1f);
                    CHECK(flow.CellEditorId() == "Seyda Neen");
                    CHECK(flow.World().cell.exterior);

                    // Returning through the Customs door must not restart the CharGen interview.
                    std::string customsDoor;
                    const EsmCell *ext = flow.World().esm.FindCell("Seyda Neen");
                    if (ext != nullptr) {
                        for (const EsmRef &ref : ext->refs) {
                            if (ref.baseEditorId == "chargen customs door") {
                                customsDoor = ref.editorId;
                                break;
                            }
                        }
                    }
                    CHECK(!customsDoor.empty());
                    flowError.clear();
                    CHECK(!customsDoor.empty() && flow.TeleportThroughDoor(customsDoor, &flowError));
                    CHECK(flow.CellEditorId() == "Seyda Neen, Census and Excise Office");
                    for (int i = 0; i < 30; ++i) {
                        if (flow.MessageBoxOpen())
                            flow.DismissMessageBox();
                        flow.Update(0.1f);
                    }
                    CHECK(flow.ActiveChargenMenu() == ChargenMenu::None);
                    GameInstance *returnedPaper = findInst("chargen statssheet");
                    CHECK(returnedPaper != nullptr && returnedPaper->collected && !returnedPaper->disabled);

                    // Talking to Socucius again must not start a second CharGenClassNPC script.
                    auto lowerText = [](std::string value) {
                        for (char &ch : value)
                            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                        return value;
                    };
                    NpcSnapshot returnedSocucius;
                    bool foundReturnedSocucius = false;
                    for (const NpcSnapshot &npc : flow.Npcs()) {
                        if (lowerText(npc.baseEditorId) == "chargen class") {
                            returnedSocucius = npc;
                            foundReturnedSocucius = true;
                            break;
                        }
                    }
                    CHECK(foundReturnedSocucius);
                    if (foundReturnedSocucius) {
                        auto talkTo = [&]() {
                            const Vec3 feet{returnedSocucius.position.x - 0.5f, returnedSocucius.position.y,
                                            returnedSocucius.position.z};
                            flow.SetPlayerPosition(feet);
                            const Vec3 eye{feet.x, feet.y + 1.5f * flow.PlayerScale(), feet.z};
                            const Vec3 target{returnedSocucius.position.x, returnedSocucius.position.y + 1.0f,
                                              returnedSocucius.position.z};
                            const float dx = target.x - eye.x, dy = target.y - eye.y, dz = target.z - eye.z;
                            const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
                            flow.SetPlayerAim(std::atan2(dx / len, -dz / len), std::asin(dy / len));
                            return flow.Interact();
                        };
                        CHECK(talkTo());
                        CHECK(flow.Dialogue().active);
                        CHECK(lowerText(flow.Dialogue().npcName).find("socucius") != std::string::npos);
                        flow.EndDialogue();
                        for (int i = 0; i < 20; ++i) {
                            if (flow.MessageBoxOpen())
                                flow.DismissMessageBox();
                            flow.Update(0.1f);
                        }
                        CHECK(flow.ActiveChargenMenu() == ChargenMenu::None);
                        CHECK(flow.ItemCount("CharGen StatsSheet") == 1);
                        CHECK(returnedPaper != nullptr && returnedPaper->collected && !returnedPaper->disabled);
                        CHECK(talkTo());
                        flow.EndDialogue();
                        CHECK(flow.ActiveChargenMenu() == ChargenMenu::None);
                    }
                }
            }
        }
    }
}

} // namespace

int main()
{
    const std::filesystem::path tempDir = std::filesystem::temp_directory_path() / "openck_m9_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    TestLazyBsa(tempDir);
    TestNetImmerse4Helpers(tempDir);
    TestDxtDecode();
    PhysicsWorld::InitializeJolt();
    TestSingleCellSpawn(tempDir);
    TestSyntheticDoorTeleport(tempDir);
    TestRealMorrowindSmoke();
    PhysicsWorld::ShutdownJolt();

    std::filesystem::remove_all(tempDir, ec);
    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
