// Standalone M11 test (no QtTest): TES3 LTEX/VTEX terrain textures, terrain texture batches,
// incremental GL mesh-cache planning, exact-grid save/load, swimming physics and licensed
// Morrowind exterior texture smoke coverage.
#include "game/GameSession.hpp"
#include "io/EsmReader.hpp"
#include "render/GameWorld.hpp"
#include "render/GlRenderer.hpp"
#include "security/OwnershipGuard.hpp"
#include "PhysicsWorld.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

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

double WorkingSetMb()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
        return double(counters.WorkingSetSize) / (1024.0 * 1024.0);
#endif
    return 0.0;
}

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

std::string ReadText(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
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

void AddTes3Object(Bytes &out, const char *type, const char *editorId, const char *fullName, const char *modelPath)
{
    Bytes payload;
    Bytes name;
    name.Str(editorId);
    name.U8(0);
    AddTes3Sub(payload, "NAME", name);
    if (fullName != nullptr && fullName[0] != '\0') {
        Bytes fnam;
        fnam.Str(fullName);
        fnam.U8(0);
        AddTes3Sub(payload, "FNAM", fnam);
    }
    if (modelPath != nullptr && modelPath[0] != '\0') {
        Bytes modl;
        modl.Str(modelPath);
        modl.U8(0);
        AddTes3Sub(payload, "MODL", modl);
    }
    AddTes3Record(out, type, payload);
}

void AddTes3Ltex(Bytes &out, const char *editorId, int32_t index, const char *texturePath)
{
    Bytes payload;
    Bytes name;
    name.Str(editorId);
    name.U8(0);
    AddTes3Sub(payload, "NAME", name);
    Bytes intv;
    intv.I32(index);
    AddTes3Sub(payload, "INTV", intv);
    Bytes data;
    data.Str(texturePath);
    data.U8(0);
    AddTes3Sub(payload, "DATA", data);
    AddTes3Record(out, "LTEX", payload);
}

void AddTes3CellRecord(Bytes &out, const char *editorId, uint32_t flags, int32_t gridX, int32_t gridY,
                       const std::vector<Bytes> &refs)
{
    Bytes cell;
    Bytes name;
    name.Str(editorId);
    name.U8(0);
    AddTes3Sub(cell, "NAME", name);
    Bytes data;
    data.U32(flags);
    data.I32(gridX);
    data.I32(gridY);
    AddTes3Sub(cell, "DATA", data);
    for (const Bytes &ref : refs)
        cell.Append(ref);
    AddTes3Record(out, "CELL", cell);
}

Bytes MakeTes3Ref(uint32_t refNum, const char *base, float x, float y, float z)
{
    Bytes ref;
    Bytes frmr;
    frmr.U32(refNum);
    AddTes3Sub(ref, "FRMR", frmr);
    Bytes name;
    name.Str(base);
    name.U8(0);
    AddTes3Sub(ref, "NAME", name);
    Bytes data;
    data.F32(x);
    data.F32(y);
    data.F32(z);
    data.F32(0.0f);
    data.F32(0.0f);
    data.F32(0.0f);
    AddTes3Sub(ref, "DATA", data);
    return ref;
}

Bytes MakeTes3DoorRef(uint32_t refNum, const char *base, float x, float y, float z, float dx, float dy, float dz)
{
    Bytes ref = MakeTes3Ref(refNum, base, x, y, z);
    Bytes dodt;
    dodt.F32(dx);
    dodt.F32(dy);
    dodt.F32(dz);
    dodt.F32(0.0f);
    dodt.F32(0.0f);
    dodt.F32(0.0f);
    AddTes3Sub(ref, "DODT", dodt);
    return ref;
}

// Height at vertex (x, y) = (offset + y + x) * 8 game units.
Bytes BuildLandPayload(int32_t gx, int32_t gy, float offset, bool withNormals, bool withColors,
                       const std::vector<uint16_t> *vtex = nullptr)
{
    Bytes payload;
    Bytes intv;
    intv.I32(gx);
    intv.I32(gy);
    AddTes3Sub(payload, "INTV", intv);
    Bytes data;
    data.U32((withNormals ? 1u : 0u) | (withColors ? 2u : 0u) | 4u);
    AddTes3Sub(payload, "DATA", data);
    if (withNormals) {
        Bytes vnml;
        vnml.Zeros(EsmLandData::kNumVerts * 3u);
        for (size_t i = 0; i < EsmLandData::kNumVerts; ++i)
            vnml.b[i * 3u + 2u] = 127;
        AddTes3Sub(payload, "VNML", vnml);
    }
    Bytes vhgt;
    vhgt.F32(offset);
    for (int y = 0; y < EsmLandData::kSize; ++y) {
        for (int x = 0; x < EsmLandData::kSize; ++x)
            vhgt.U8(static_cast<uint8_t>(int8_t((y == 0 && x == 0) ? 0 : 1)));
    }
    vhgt.Zeros(3);
    AddTes3Sub(payload, "VHGT", vhgt);
    if (withColors) {
        Bytes vclr;
        for (size_t i = 0; i < EsmLandData::kNumVerts; ++i) {
            vclr.U8(64);
            vclr.U8(128);
            vclr.U8(32);
        }
        AddTes3Sub(payload, "VCLR", vclr);
    }
    if (vtex != nullptr) {
        Bytes vt;
        for (size_t i = 0; i < EsmLandData::kNumTextures; ++i)
            vt.U16((*vtex)[i]);
        AddTes3Sub(payload, "VTEX", vt);
    }
    return payload;
}

void AddTes3Land(Bytes &out, int32_t gx, int32_t gy, float offset, bool withNormals = true, bool withColors = true,
                 const std::vector<uint16_t> *vtex = nullptr)
{
    AddTes3Record(out, "LAND", BuildLandPayload(gx, gy, offset, withNormals, withColors, vtex));
}

// ---- NetImmerse 4.0.0.2 quad fixture -----------------------------------------

void AddNif4String(Bytes &out, const std::string &s)
{
    out.U32(static_cast<uint32_t>(s.size()));
    out.Str(s);
}

std::vector<uint8_t> BuildQuadNif4()
{
    Bytes out;
    out.Str("NetImmerse File Format, Version 4.0.0.2\n");
    out.U32(0x04000002u);
    out.U32(3);
    {
        Bytes data;
        data.U16(4);
        data.I32(1);
        const float verts[12] = {-100, -100, 0, 100, -100, 0, 100, 100, 0, -100, 100, 0};
        for (float v : verts)
            data.F32(v);
        data.I32(1);
        const float normals[12] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
        for (float v : normals)
            data.F32(v);
        data.F32(0);
        data.F32(0);
        data.F32(0);
        data.F32(10.0f);
        data.I32(0);
        data.U16(1);
        data.I32(1);
        const float uvs[8] = {0, 0, 1, 0, 1, 1, 0, 1};
        for (float v : uvs)
            data.F32(v);
        data.U16(2);
        data.U32(6);
        const uint16_t idx[6] = {0, 1, 2, 0, 2, 3};
        for (uint16_t i : idx)
            data.U16(i);
        data.U16(0);
        AddNif4String(out, "NiTriShapeData");
        out.Append(data);
    }
    {
        Bytes node;
        AddNif4String(node, "TestRoot");
        node.I32(-1);
        node.I32(-1);
        node.U16(0);
        node.F32(0);
        node.F32(0);
        node.F32(0);
        const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        for (float v : identity)
            node.F32(v);
        node.F32(1.0f);
        node.F32(0);
        node.F32(0);
        node.F32(0);
        node.U32(0);
        node.I32(0);
        node.U32(1);
        node.I32(2);
        node.U32(0);
        AddNif4String(out, "NiNode");
        out.Append(node);
    }
    {
        Bytes shape;
        AddNif4String(shape, "TestShape");
        shape.I32(-1);
        shape.I32(-1);
        shape.U16(0);
        shape.F32(0);
        shape.F32(0);
        shape.F32(0);
        const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        for (float v : identity)
            shape.F32(v);
        shape.F32(1.0f);
        shape.F32(0);
        shape.F32(0);
        shape.F32(0);
        shape.U32(0);
        shape.I32(0);
        shape.I32(0);
        shape.I32(-1);
        AddNif4String(out, "NiTriShape");
        out.Append(shape);
    }
    out.U32(1);
    out.I32(1);
    return out.b;
}

// ---- Tests --------------------------------------------------------------------

void TestLtexAndVtexParsing(const std::filesystem::path &tempDir)
{
    std::vector<uint16_t> vtex(EsmLandData::kNumTextures, 0);
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x)
            vtex[size_t(y) * 16u + size_t(x)] = ((x + y) % 4 == 0) ? 0 : uint16_t(1 + ((x * 3 + y) % 3));
    }
    Bytes esm;
    AppendTes3Header(esm);
    AddTes3Ltex(esm, "Sand", 0, "Tx_sand_01.tga");
    AddTes3Ltex(esm, "Rock", 1, "Tx_coastal_rock_01.tga");
    AddTes3Ltex(esm, "Grass", 2, "Tx_grass.bmp");
    AddTes3CellRecord(esm, "LtexCell", 0x46, 0, 0, {});
    AddTes3Land(esm, 0, 0, 10.0f, true, true, &vtex);

    const std::filesystem::path esmPath = tempDir / "ltex_vtex.esm";
    CHECK(WriteBytes(esmPath, esm.b));

    EsmPlugin plugin;
    std::string error;
    CHECK(EsmReader::LoadFile(esmPath.u8string(), plugin, error));
    CHECK(plugin.landTextures.size() == 3);
    const EsmLandTexture *t0 = plugin.FindLandTexture(0);
    const EsmLandTexture *t1 = plugin.FindLandTexture(1);
    const EsmLandTexture *t2 = plugin.FindLandTexture(2);
    CHECK(t0 != nullptr && t0->editorId == "Sand" && t0->index == 0 && t0->texturePath == "Tx_sand_01.tga");
    CHECK(t1 != nullptr && t1->editorId == "Rock" && t1->index == 1 && t1->texturePath == "Tx_coastal_rock_01.tga");
    CHECK(t2 != nullptr && t2->editorId == "Grass" && t2->index == 2 && t2->texturePath == "Tx_grass.bmp");
    CHECK(plugin.FindLandTexture(3) == nullptr);

    EsmLandData land;
    error.clear();
    CHECK(EsmReader::LoadLand(plugin, 0, 0, land, &error));
    CHECK(land.hasTextures && land.textures.size() == EsmLandData::kNumTextures);
    CHECK(land.textures == vtex);

    EsmPlugin memoryPlugin;
    error.clear();
    CHECK(EsmReader::Parse(esm.b.data(), esm.b.size(), memoryPlugin, error));
    CHECK(memoryPlugin.landTextures.size() == 3);
    const EsmLandData *inlineLand = memoryPlugin.FindInlineLand(0, 0);
    CHECK(inlineLand != nullptr && inlineLand->hasTextures && inlineLand->textures == vtex);

    // Truncated VTEX subrecord is rejected.
    {
        Bytes bad;
        Bytes intv;
        intv.I32(0);
        intv.I32(0);
        AddTes3Sub(bad, "INTV", intv);
        Bytes vt;
        vt.Zeros(100);
        AddTes3Sub(bad, "VTEX", vt);
        EsmLandData out;
        error.clear();
        CHECK(!EsmReader::ParseLand(bad.b.data(), bad.b.size(), out, error));
        CHECK(error.find("VTEX") != std::string::npos);
    }
    // LTEX without INTV and truncated ESM payloads are rejected.
    {
        Bytes noIntv;
        AppendTes3Header(noIntv);
        Bytes payload;
        Bytes name;
        name.Str("NoIndex");
        name.U8(0);
        AddTes3Sub(payload, "NAME", name);
        Bytes data;
        data.Str("Tx_x.tga");
        data.U8(0);
        AddTes3Sub(payload, "DATA", data);
        AddTes3Record(noIntv, "LTEX", payload);
        EsmPlugin badPlugin;
        error.clear();
        CHECK(!EsmReader::Parse(noIntv.b.data(), noIntv.b.size(), badPlugin, error));
        CHECK(error.find("LTEX") != std::string::npos);

        error.clear();
        CHECK(!EsmReader::Parse(esm.b.data(), esm.b.size() / 2, badPlugin, error));
        CHECK(!error.empty());
    }
    std::printf("LTEX/VTEX: ltex=3 vtexTiles=256 mapping=vtex-1 fallbackDefault=ok truncated=rejected\n");
}

void TestTerrainTextureBatches(const std::filesystem::path &tempDir)
{
    std::vector<uint16_t> vtex(EsmLandData::kNumTextures, 0);
    vtex[0 * 16 + 0] = 1;    // LTEX 0: Tx_a.tga
    vtex[0 * 16 + 1] = 2;    // LTEX 1: Tx_b.tga
    vtex[15 * 16 + 15] = 3;  // LTEX 2: Tx_c.tga
    vtex[0 * 16 + 2] = 4;    // LTEX 3 missing -> default texture

    Bytes esm;
    AppendTes3Header(esm);
    AddTes3Ltex(esm, "A", 0, "Tx_a.tga");
    AddTes3Ltex(esm, "B", 1, "Tx_b.tga");
    AddTes3Ltex(esm, "C", 2, "Tx_c.tga");
    AddTes3CellRecord(esm, "TexTerrain", 0x46, 0, 0, {});
    AddTes3Land(esm, 0, 0, 10.0f, true, true, &vtex);
    const std::filesystem::path esmPath = tempDir / "terrain_textures.esm";
    CHECK(WriteBytes(esmPath, esm.b));

    GameWorld world;
    std::string error;
    const bool loaded = LoadGameWorld(esmPath.u8string(), world, error, "TexTerrain");
    CHECK(loaded);
    if (!loaded)
        std::fprintf(stderr, "terrain texture load error: %s\n", error.c_str());
    CHECK(world.models.size() == 1);
    if (world.models.size() == 1) {
        const NifModel &nif = world.models[0].nif;
        CHECK(nif.vertices.size() == 4225);
        CHECK(nif.indices.size() == 8192u * 3u);
        CHECK(nif.shapes.size() == 4);
        std::map<std::string, const NifShape *> byTexture;
        size_t totalIndices = 0;
        for (const NifShape &shape : nif.shapes) {
            byTexture[shape.diffuseTexture] = &shape;
            totalIndices += shape.indexCount;
        }
        CHECK(totalIndices == 8192u * 3u);
        const NifShape *a = byTexture.count("Tx_a.tga") ? byTexture["Tx_a.tga"] : nullptr;
        const NifShape *b = byTexture.count("Tx_b.tga") ? byTexture["Tx_b.tga"] : nullptr;
        const NifShape *c = byTexture.count("Tx_c.tga") ? byTexture["Tx_c.tga"] : nullptr;
        const NifShape *def = byTexture.count("textures/_land_default.dds") ? byTexture["textures/_land_default.dds"]
                                                                           : nullptr;
        CHECK(a != nullptr && a->indexCount == 16u * 6u);
        CHECK(b != nullptr && b->indexCount == 16u * 6u);
        CHECK(c != nullptr && c->indexCount == 16u * 6u);
        CHECK(def != nullptr && def->indexCount == 253u * 16u * 6u);

        auto rangeOf = [&](const NifShape *shape, int &minIx, int &maxIx, int &minIy, int &maxIy) {
            minIx = minIy = 1000;
            maxIx = maxIy = -1;
            if (shape == nullptr)
                return;
            for (uint32_t i = shape->firstIndex; i < shape->firstIndex + shape->indexCount; ++i) {
                const uint32_t v = nif.indices[i];
                const int ix = int(v % 65u);
                const int iy = int(v / 65u);
                minIx = std::min(minIx, ix);
                maxIx = std::max(maxIx, ix);
                minIy = std::min(minIy, iy);
                maxIy = std::max(maxIy, iy);
            }
        };
        int minX = 0, maxX = 0, minY = 0, maxY = 0;
        rangeOf(a, minX, maxX, minY, maxY);
        CHECK(minX == 0 && maxX == 4 && minY == 0 && maxY == 4);
        rangeOf(b, minX, maxX, minY, maxY);
        CHECK(minX == 4 && maxX == 8 && minY == 0 && maxY == 4);
        rangeOf(c, minX, maxX, minY, maxY);
        CHECK(minX == 60 && maxX == 64 && minY == 60 && maxY == 64);
        rangeOf(def, minX, maxX, minY, maxY);
        CHECK(minX == 0 && maxX == 64 && minY == 0 && maxY == 64);
        // VCLR vertex colors are preserved for shader modulation.
        CHECK_NEAR(nif.vertices[0].r, 64.0f / 255.0f, 1e-4);
        CHECK_NEAR(nif.vertices[0].g, 128.0f / 255.0f, 1e-4);
        CHECK_NEAR(nif.vertices[0].b, 32.0f / 255.0f, 1e-4);
        std::printf("Terrain textures: batches=4 Tx_a.tga=96 Tx_b.tga=96 Tx_c.tga=96 "
                    "default=24288 tiles(0,0)/(1,0)/(15,15)/(2,0)=mapped vclr=preserved\n");
    }
}

void TestMeshCachePlan()
{
    const std::vector<std::string> resident = {"model/a.nif", "model/b.nif", "__terrain__:-2,-9"};
    const std::vector<std::string> next = {"model/b.nif", "model/c.nif", "__terrain__:-2,-9", "__terrain__:-1,-9"};
    const MeshCachePlan plan = PlanMeshCacheUpdate(resident, next);
    CHECK(plan.removedKeys.size() == 1 && plan.removedKeys[0] == "model/a.nif");
    CHECK(plan.uploadIndices.size() == 2);
    if (plan.uploadIndices.size() == 2) {
        CHECK(plan.uploadIndices[0] == 1);
        CHECK(plan.uploadIndices[1] == 3);
    }
    CHECK(plan.retained == 2);

    const MeshCachePlan same = PlanMeshCacheUpdate(resident, resident);
    CHECK(same.removedKeys.empty() && same.uploadIndices.empty() && same.retained == resident.size());

    const MeshCachePlan dup = PlanMeshCacheUpdate({"a"}, {"b", "b"});
    CHECK(dup.removedKeys.size() == 1 && dup.removedKeys[0] == "a");
    CHECK(dup.uploadIndices.size() == 1 && dup.uploadIndices[0] == 0);
    CHECK(dup.retained == 1);
    std::printf("Mesh cache plan: retained=2 uploaded=2 removed=1 noop=ok duplicates=deduped\n");
}

void TestExactGridSaveLoad(const std::filesystem::path &tempDir)
{
    const std::filesystem::path dataDir = tempDir / "save_grid";
    CHECK(WriteBytes(dataDir / "meshes" / "test" / "floor.nif", BuildQuadNif4()));

    Bytes esm;
    AppendTes3Header(esm);
    AddTes3Object(esm, "STAT", "FloorStat", "Floor", "meshes\\test\\floor.nif");
    AddTes3Object(esm, "DOOR", "TestDoor", "Door", "meshes\\test\\floor.nif");
    AddTes3CellRecord(esm, "StartCell", 0x1, 0, 0,
                      {MakeTes3Ref(1, "FloorStat", 0, 0, 0),
                       MakeTes3DoorRef(2, "TestDoor", 200, 0, 0, 45056.0f, 45056.0f, 50.0f)});
    AddTes3CellRecord(esm, "DupExterior", 0x46, 0, 0, {MakeTes3Ref(1, "FloorStat", 4096, 4096, 0)});
    AddTes3CellRecord(esm, "DupExterior", 0x46, 5, 5, {MakeTes3Ref(1, "FloorStat", 45056, 45056, 0)});
    const std::filesystem::path esmPath = dataDir / "save_grid.esm";
    CHECK(WriteBytes(esmPath, esm.b));

    const std::filesystem::path savePath = tempDir / "save_grid.json";
    {
        GameSession session;
        std::string error;
        CHECK(session.Initialize(esmPath.u8string(), &error, "StartCell"));
        CHECK(session.TeleportThroughDoor("TestDoor#2", &error));
        CHECK(session.CellEditorId() == "DupExterior");
        CHECK(session.World().cell.gridX == 5 && session.World().cell.gridY == 5);
        error.clear();
        CHECK(session.Save(savePath.u8string(), &error));
        const std::string text = ReadText(savePath);
        CHECK(text.find("\"hasGrid\": true") != std::string::npos);
        CHECK(text.find("\"gridX\": 5") != std::string::npos);
        CHECK(text.find("\"gridY\": 5") != std::string::npos);
        CHECK(text.find("\"cell\": \"DupExterior\"") != std::string::npos);
    }
    // Exact-grid round-trip: same-named cell must restore to grid (5,5), not (0,0).
    {
        GameSession session;
        std::string error;
        CHECK(session.Initialize(esmPath.u8string(), &error, "StartCell"));
        error.clear();
        CHECK(session.Load(savePath.u8string(), &error));
        if (!error.empty())
            std::fprintf(stderr, "exact-grid load error: %s\n", error.c_str());
        CHECK(session.CellEditorId() == "DupExterior");
        CHECK(session.World().cell.gridX == 5 && session.World().cell.gridY == 5);
        CHECK(session.World().streamedCells.size() == 1);
        CHECK(session.World().FindStreamedCell(5, 5) != nullptr);
        CHECK(session.World().FindStreamedCell(0, 0) == nullptr);
        const Vec3 pos = session.PlayerPosition();
        CHECK_NEAR(pos.x, 450.56f, 0.5);
        CHECK_NEAR(pos.z, -450.56f, 0.5);
    }
    // Legacy save without hasGrid/gridX/gridY falls back to name lookup (first DupExterior = (0,0)).
    {
        const std::filesystem::path legacyPath = tempDir / "save_legacy.json";
        const std::string legacy =
            "{\n"
            "  \"version\": 1,\n"
            "  \"cell\": \"DupExterior\",\n"
            "  \"player\": {\"x\": 40.96, \"y\": 0.05, \"z\": -40.96, \"yaw\": 0.0, \"pitch\": 0.0},\n"
            "  \"stats\": {\"health\": 100, \"maxHealth\": 100, \"magicka\": 50, \"maxMagicka\": 50, "
            "\"stamina\": 100, \"maxStamina\": 100, \"level\": 1, \"xp\": 0, \"dead\": false},\n"
            "  \"inventory\": {}, \"equipment\": {}, \"quests\": {},\n"
            "  \"defeatedNpcs\": [], \"collectedPickups\": [], \"openedContainers\": []\n"
            "}\n";
        CHECK(WriteBytes(legacyPath, std::vector<uint8_t>(legacy.begin(), legacy.end())));
        GameSession session;
        std::string error;
        CHECK(session.Initialize(esmPath.u8string(), &error, "StartCell"));
        error.clear();
        CHECK(session.Load(legacyPath.u8string(), &error));
        CHECK(session.CellEditorId() == "DupExterior");
        CHECK(session.World().cell.gridX == 0 && session.World().cell.gridY == 0);
        CHECK(session.World().FindStreamedCell(0, 0) != nullptr);
        CHECK(session.World().FindStreamedCell(5, 5) == nullptr);
        const Vec3 pos = session.PlayerPosition();
        CHECK_NEAR(pos.x, 40.96f, 0.5);
        CHECK_NEAR(pos.z, -40.96f, 0.5);
    }
    // Interior saves persist hasGrid=false and load normally.
    {
        const std::filesystem::path interiorPath = tempDir / "save_interior.json";
        GameSession session;
        std::string error;
        CHECK(session.Initialize(esmPath.u8string(), &error, "StartCell"));
        error.clear();
        CHECK(session.Save(interiorPath.u8string(), &error));
        const std::string text = ReadText(interiorPath);
        CHECK(text.find("\"hasGrid\": false") != std::string::npos);
        CHECK(text.find("\"cell\": \"StartCell\"") != std::string::npos);
    }
    // hasGrid=true without gridX/gridY is rejected.
    {
        const std::filesystem::path badPath = tempDir / "save_bad_grid.json";
        const std::string bad =
            "{\n"
            "  \"version\": 1,\n"
            "  \"cell\": \"DupExterior\",\n"
            "  \"hasGrid\": true,\n"
            "  \"player\": {\"x\": 0, \"y\": 0, \"z\": 0, \"yaw\": 0, \"pitch\": 0},\n"
            "  \"stats\": {\"health\": 100, \"maxHealth\": 100, \"magicka\": 50, \"maxMagicka\": 50, "
            "\"stamina\": 100, \"maxStamina\": 100, \"level\": 1, \"xp\": 0, \"dead\": false},\n"
            "  \"inventory\": {}, \"equipment\": {}, \"quests\": {},\n"
            "  \"defeatedNpcs\": [], \"collectedPickups\": [], \"openedContainers\": []\n"
            "}\n";
        CHECK(WriteBytes(badPath, std::vector<uint8_t>(bad.begin(), bad.end())));
        GameSession session;
        std::string error;
        CHECK(session.Initialize(esmPath.u8string(), &error, "StartCell"));
        error.clear();
        CHECK(!session.Load(badPath.u8string(), &error));
        CHECK(!error.empty());
    }
    std::printf("Exact-grid save: grid=(5,5) restored=1 legacyFallback=(0,0) interiorHasGrid=false "
                "missingGrid=rejected\n");
}

void TestSwimmingPhysics(const std::filesystem::path &tempDir)
{
    // Ramp terrain: min -5.12 m, max +5.12 m, center 0 m, so hasWater=true with open water near corners.
    Bytes esm;
    AppendTes3Header(esm);
    AddTes3CellRecord(esm, "SwimTerrain", 0x46, 0, 0, {});
    AddTes3Land(esm, 0, 0, -64.0f, false, false);
    const std::filesystem::path esmPath = tempDir / "swim.esm";
    CHECK(WriteBytes(esmPath, esm.b));

    GameSession session;
    std::string error;
    CHECK(session.Initialize(esmPath.u8string(), &error, "SwimTerrain"));
    if (!error.empty())
        std::fprintf(stderr, "swim init error: %s\n", error.c_str());
    CHECK(session.IsInitialized());
    CHECK(session.World().cell.exterior);
    CHECK(session.World().hasWater);
    CHECK(!session.IsSwimming());

    auto stepTicks = [&](int ticks, const CharacterInput &input) {
        for (int i = 0; i < ticks; ++i) {
            session.World().physics.SetCharacterInput(session.World().player, input);
            session.World().physics.StepFixed();
            session.Update(1.0f / 60.0f);
        }
    };
    auto state = [&]() { return session.World().physics.GetCharacterState(session.World().player); };

    // Hysteresis: enter below -0.05, stay swimming until above +0.15.
    session.SetPlayerPosition({5.12f, -0.02f, -5.12f});
    session.Update(1.0f / 60.0f);
    CHECK(!session.IsSwimming());
    session.SetPlayerPosition({5.12f, -0.10f, -5.12f});
    session.Update(1.0f / 60.0f);
    CHECK(session.IsSwimming());
    CHECK(session.World().physics.IsCharacterSwimming(session.World().player));
    session.SetPlayerPosition({5.12f, 0.10f, -5.12f});
    session.Update(1.0f / 60.0f);
    CHECK(session.IsSwimming());
    session.SetPlayerPosition({5.12f, 0.20f, -5.12f});
    session.Update(1.0f / 60.0f);
    CHECK(!session.IsSwimming());
    CHECK(!session.World().physics.IsCharacterSwimming(session.World().player));

    // Idle buoyancy lifts the player gently toward the surface.
    const Vec3 waterPos{5.12f, -1.5f, -5.12f};
    session.SetPlayerPosition(waterPos);
    session.Update(1.0f / 60.0f);
    CHECK(session.IsSwimming());
    CharacterInput idle;
    stepTicks(10, idle);
    const float yIdle = state().position.y;
    CHECK(yIdle > waterPos.y + 0.002f);
    CHECK(yIdle < 0.0f);

    // Space ascends faster than idle buoyancy.
    session.SetPlayerPosition(waterPos);
    session.Update(1.0f / 60.0f);
    CharacterInput ascend;
    ascend.jump = true;
    stepTicks(10, ascend);
    const float yAscend = state().position.y;
    CHECK(yAscend > yIdle + 0.005f);

    // Ctrl/C (crouch) dives below the starting depth.
    session.SetPlayerPosition(waterPos);
    session.Update(1.0f / 60.0f);
    CharacterInput dive;
    dive.crouch = true;
    stepTicks(10, dive);
    const float yDive = state().position.y;
    CHECK(yDive < waterPos.y - 0.002f);

    // Horizontal movement is damped while swimming.
    session.SetPlayerPosition(waterPos);
    session.Update(1.0f / 60.0f);
    CharacterInput swim;
    swim.velocity = {4.0f, 0.0f, 0.0f};
    stepTicks(6, swim);
    const float vx = state().velocity.x;
    CHECK(vx > 1.0f && vx < 3.2f);

    // Exiting water clears swim mode.
    session.SetPlayerPosition({40.96f, 0.5f, -40.96f});
    session.Update(1.0f / 60.0f);
    CHECK(!session.IsSwimming());
    CHECK(!session.World().physics.IsCharacterSwimming(session.World().player));
    std::printf("Swimming: enterY=-0.10 hysteresis=ok idleDy=%.4f jumpDy=%.4f diveDy=%.4f dampedVx=%.2f "
                "exit=ok\n",
                yIdle - waterPos.y, yAscend - waterPos.y, yDive - waterPos.y, vx);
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
        std::printf("Morrowind M11 smoke: skipped (no licensed local Morrowind install detected)\n");
        return;
    }
    const std::filesystem::path dataDir = std::filesystem::u8path(mwInstall->dataPath);
    const std::filesystem::path realEsm = dataDir / "Morrowind.esm";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(realEsm, ec)) {
        std::printf("Morrowind M11 smoke: skipped (licensed install has no Morrowind.esm)\n");
        return;
    }

    GameWorld world;
    std::string error;
    const bool loaded = LoadGameWorld(realEsm.u8string(), world, error, "Seyda Neen");
    CHECK(loaded);
    if (!loaded) {
        std::fprintf(stderr, "real Seyda Neen M11 load error: %s\n", error.c_str());
        return;
    }
    CHECK(world.esm.landTextures.size() >= 100);
    const EsmLandTexture *ltex0 = world.esm.FindLandTexture(0);
    CHECK(ltex0 != nullptr && !ltex0->texturePath.empty());
    CHECK(ltex0 != nullptr && ltex0->editorId == "Sand");

    EsmLandData land;
    error.clear();
    CHECK(EsmReader::LoadLand(world.esm, -2, -9, land, &error));
    CHECK(land.hasTextures && land.textures.size() == EsmLandData::kNumTextures);
    bool vtexIndicesValid = true;
    for (uint16_t v : land.textures) {
        if (v == 0)
            continue;
        if (world.esm.FindLandTexture(static_cast<int32_t>(v) - 1) == nullptr)
            vtexIndicesValid = false;
    }
    CHECK(vtexIndicesValid);

    const GameModel *activeTerrain = nullptr;
    size_t totalBatches = 0;
    size_t bsaResolved = 0;
    size_t terrainShapesChecked = 0;
    for (const GameModel &model : world.models) {
        if (model.relativePath.rfind("__terrain__:", 0) != 0)
            continue;
        if (model.relativePath == "__terrain__:-2,-9")
            activeTerrain = &model;
        for (const NifShape &shape : model.nif.shapes) {
            ++terrainShapesChecked;
            if (shape.diffuseTexture.empty())
                continue;
            ++totalBatches;
            std::string candidate = shape.diffuseTexture;
            std::replace(candidate.begin(), candidate.end(), '\\', '/');
            for (char &ch : candidate)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (candidate.rfind("textures/", 0) != 0)
                candidate = "textures/" + candidate;
            if (candidate.size() >= 4 && candidate.compare(candidate.size() - 4, 4, ".tga") == 0)
                candidate = candidate.substr(0, candidate.size() - 4) + ".dds";
            else if (candidate.size() >= 4 && candidate.compare(candidate.size() - 4, 4, ".bmp") == 0)
                candidate = candidate.substr(0, candidate.size() - 4) + ".dds";
            bool found = false;
            for (const BsaReader &bsa : world.bsaArchives) {
                if (bsa.Contains(candidate)) {
                    found = true;
                    break;
                }
            }
            if (found)
                ++bsaResolved;
        }
    }
    CHECK(activeTerrain != nullptr);
    if (activeTerrain != nullptr) {
        size_t indices = 0;
        for (const NifShape &shape : activeTerrain->nif.shapes) {
            indices += shape.indexCount;
            CHECK(!shape.diffuseTexture.empty());
        }
        CHECK(indices == 8192u * 3u);
        CHECK(activeTerrain->nif.shapes.size() >= 4);
    }
    CHECK(totalBatches >= 20);
    CHECK(bsaResolved == totalBatches); // every 3x3 terrain texture batch resolves to a BSA .dds
    CHECK(world.modelErrors.empty());
    CHECK(VerifyCellPlayer(world, error));
    const CharacterState st = world.physics.GetCharacterState(world.player);
    CHECK(st.onGround);
    CHECK_NEAR(st.position.y, 0.72f, 0.15f);
    const double ws = WorkingSetMb();
    CHECK(ws < 1024.0);
    std::printf("Morrowind terrain textures: ltex=%zu cell(-2,-9) batches=%zu bsaResolved=%zu/%zu "
                "totalTerrainBatches=%zu spawnY=%.2f grounded=1 modelErrors=0 working_set_mb=%.1f\n",
                world.esm.landTextures.size(), activeTerrain != nullptr ? activeTerrain->nif.shapes.size() : 0,
                bsaResolved, totalBatches, totalBatches, st.position.y, ws);
    (void)terrainShapesChecked;
}

} // namespace

int main()
{
    const std::filesystem::path tempDir = std::filesystem::temp_directory_path() / "openck_m11_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    TestLtexAndVtexParsing(tempDir);
    TestMeshCachePlan();
    PhysicsWorld::InitializeJolt();
    TestTerrainTextureBatches(tempDir);
    TestExactGridSaveLoad(tempDir);
    TestSwimmingPhysics(tempDir);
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
