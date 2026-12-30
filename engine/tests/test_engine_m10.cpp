// Standalone M10 test (no QtTest): TES3 LAND parsing, terrain mesh + Jolt collision,
// 3x3 exterior cell streaming, exact-grid DODT teleports, NPC/CREA fallback and
// conditional licensed Morrowind exterior smoke coverage.
#include "game/GameSession.hpp"
#include "io/EsmReader.hpp"
#include "io/NifReader.hpp"
#include "render/GameWorld.hpp"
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

void AddTes3Object(Bytes &out, const char *type, const char *editorId, const char *fullName, const char *modelPath,
                   const char *race = nullptr)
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
    if (race != nullptr && race[0] != '\0') {
        Bytes rnam;
        rnam.Str(race);
        rnam.U8(0);
        AddTes3Sub(payload, "RNAM", rnam);
    }
    if (modelPath != nullptr && modelPath[0] != '\0') {
        Bytes modl;
        modl.Str(modelPath);
        modl.U8(0);
        AddTes3Sub(payload, "MODL", modl);
    }
    AddTes3Record(out, type, payload);
}

Bytes AddTes3CellRecord(Bytes &out, const char *editorId, uint32_t flags, int32_t gridX, int32_t gridY,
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
    return cell;
}

Bytes MakeTes3Ref(uint32_t refNum, const char *base, float x, float y, float z, float rz = 0.0f)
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
    data.F32(rz);
    AddTes3Sub(ref, "DATA", data);
    return ref;
}

Bytes MakeTes3DoorRef(uint32_t refNum, const char *base, float x, float y, float z, const char *destCell, float dx,
                      float dy, float dz, float drz)
{
    Bytes ref = MakeTes3Ref(refNum, base, x, y, z);
    Bytes dodt;
    dodt.F32(dx);
    dodt.F32(dy);
    dodt.F32(dz);
    dodt.F32(0.0f);
    dodt.F32(0.0f);
    dodt.F32(drz);
    AddTes3Sub(ref, "DODT", dodt);
    if (destCell != nullptr && destCell[0] != '\0') {
        Bytes dnam;
        dnam.Str(destCell);
        dnam.U8(0);
        AddTes3Sub(ref, "DNAM", dnam);
    }
    return ref;
}

// Height at vertex (x, y) = (offset + y + x) * 8 game units.
Bytes BuildLandPayload(int32_t gx, int32_t gy, float offset, bool withNormals, bool withColors)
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
    vhgt.Zeros(3); // real 4.0.0.2 VHGT is 4232 bytes (3 padding bytes after the deltas)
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
    return payload;
}

void AddTes3Land(Bytes &out, int32_t gx, int32_t gy, float offset, bool withNormals = true, bool withColors = true)
{
    AddTes3Record(out, "LAND", BuildLandPayload(gx, gy, offset, withNormals, withColors));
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

void TestLandParsing(const std::filesystem::path &tempDir)
{
    const Bytes payload = BuildLandPayload(-2, -9, 10.0f, true, true);
    EsmLandData land;
    std::string error;
    CHECK(EsmReader::ParseLand(payload.b.data(), payload.b.size(), land, error));
    if (!error.empty())
        std::fprintf(stderr, "ParseLand error: %s\n", error.c_str());
    CHECK(land.gridX == -2 && land.gridY == -9);
    CHECK(land.hasHeights && land.hasNormals && land.hasColors);
    CHECK(land.heights.size() == EsmLandData::kNumVerts);
    CHECK_NEAR(land.heights[0], 80.0f, 1e-4);                       // (10 + 0 + 0) * 8
    CHECK_NEAR(land.heights[1], 88.0f, 1e-4);                       // (10 + 0 + 1) * 8
    CHECK_NEAR(land.heights[2u + 3u * 65u], 120.0f, 1e-4);          // (10 + 3 + 2) * 8
    CHECK_NEAR(land.heights[32u + 32u * 65u], 592.0f, 1e-4);        // center vertex
    CHECK_NEAR(land.minHeight, 80.0f, 1e-4);
    CHECK_NEAR(land.maxHeight, (10.0f + 128.0f) * 8.0f, 1e-4);
    CHECK(land.normals.size() == EsmLandData::kNumVerts * 3u);
    CHECK(land.normals[2] == 127);
    CHECK(land.colors.size() == EsmLandData::kNumVerts * 3u);
    CHECK(land.colors[0] == 64 && land.colors[1] == 128 && land.colors[2] == 32);

    // Optional VCLR / VNML omitted cleanly.
    {
        const Bytes minimal = BuildLandPayload(1, 2, -140.0f, false, false);
        EsmLandData parsed;
        error.clear();
        CHECK(EsmReader::ParseLand(minimal.b.data(), minimal.b.size(), parsed, error));
        CHECK(parsed.gridX == 1 && parsed.gridY == 2);
        CHECK(parsed.hasHeights && !parsed.hasNormals && !parsed.hasColors);
        CHECK_NEAR(parsed.minHeight, -140.0f * 8.0f, 1e-3);
        CHECK(parsed.maxHeight < 0.0f);
    }

    // Truncated / malformed payloads are rejected.
    {
        EsmLandData bad;
        error.clear();
        CHECK(!EsmReader::ParseLand(payload.b.data(), payload.b.size() / 2, bad, error));
        CHECK(!error.empty());

        // Missing INTV.
        Bytes noIntv;
        Bytes data;
        data.U32(4);
        AddTes3Sub(noIntv, "DATA", data);
        error.clear();
        CHECK(!EsmReader::ParseLand(noIntv.b.data(), noIntv.b.size(), bad, error));
        CHECK(error.find("INTV") != std::string::npos);

        // Truncated VHGT payload.
        Bytes shortVhgt = payload;
        // Build a clean record with a short VHGT to avoid depending on offsets inside payload.
        Bytes truncated;
        Bytes intv;
        intv.I32(0);
        intv.I32(0);
        AddTes3Sub(truncated, "INTV", intv);
        Bytes vhgt;
        vhgt.F32(1.0f);
        vhgt.Zeros(100);
        AddTes3Sub(truncated, "VHGT", vhgt);
        error.clear();
        CHECK(!EsmReader::ParseLand(truncated.b.data(), truncated.b.size(), bad, error));
        CHECK(error.find("VHGT") != std::string::npos);

        // Truncated VNML / VCLR.
        Bytes shortVnml;
        AddTes3Sub(shortVnml, "INTV", intv);
        Bytes vnml;
        vnml.Zeros(100);
        AddTes3Sub(shortVnml, "VNML", vnml);
        error.clear();
        CHECK(!EsmReader::ParseLand(shortVnml.b.data(), shortVnml.b.size(), bad, error));
        CHECK(error.find("VNML") != std::string::npos);

        Bytes shortVclr;
        AddTes3Sub(shortVclr, "INTV", intv);
        Bytes vclr;
        vclr.Zeros(100);
        AddTes3Sub(shortVclr, "VCLR", vclr);
        error.clear();
        CHECK(!EsmReader::ParseLand(shortVclr.b.data(), shortVclr.b.size(), bad, error));
        CHECK(error.find("VCLR") != std::string::npos);
        (void)shortVhgt;
    }

    // LoadFile indexes LAND by file offset and reads it lazily; in-memory Parse stores inline data.
    {
        Bytes esm;
        AppendTes3Header(esm);
        AddTes3CellRecord(esm, "TerrainCell", 0x46, -2, -9, {});
        AddTes3Land(esm, -2, -9, 10.0f, true, true);
        const std::filesystem::path esmPath = tempDir / "land_index.esm";
        CHECK(WriteBytes(esmPath, esm.b));

        EsmPlugin plugin;
        error.clear();
        CHECK(EsmReader::LoadFile(esmPath.u8string(), plugin, error));
        CHECK(plugin.lands.size() == 1);
        CHECK(plugin.FindLandRef(-2, -9) != nullptr);
        CHECK(plugin.FindLandRef(-2, -8) == nullptr);
        EsmLandData loaded;
        error.clear();
        CHECK(EsmReader::LoadLand(plugin, -2, -9, loaded, &error));
        CHECK_NEAR(loaded.heights[32u + 32u * 65u], 592.0f, 1e-4);
        error.clear();
        CHECK(!EsmReader::LoadLand(plugin, 0, 0, loaded, &error));
        CHECK(!error.empty());

        EsmPlugin memoryPlugin;
        error.clear();
        CHECK(EsmReader::Parse(esm.b.data(), esm.b.size(), memoryPlugin, error));
        CHECK(memoryPlugin.FindInlineLand(-2, -9) != nullptr);
        CHECK(EsmReader::LoadLand(memoryPlugin, -2, -9, loaded, &error));
        CHECK_NEAR(loaded.heights[0], 80.0f, 1e-4);
    }
    std::printf("LAND parse: INTV=(-2,-9) VHGT center=592 min=80 max=1104 VNML=ok VCLR=ok "
                "truncated=rejected lazyLoad=ok\n");
}

void TestTerrainMeshAndCollision(const std::filesystem::path &tempDir)
{
    // Positive-height terrain: no water, terrain mesh + Jolt collision aligned.
    {
        Bytes esm;
        AppendTes3Header(esm);
        AddTes3CellRecord(esm, "TestTerrain", 0x46, 0, 0, {});
        AddTes3Land(esm, 0, 0, 10.0f, true, true);
        const std::filesystem::path esmPath = tempDir / "terrain_positive.esm";
        CHECK(WriteBytes(esmPath, esm.b));

        GameWorld world;
        std::string error;
        const bool loaded = LoadGameWorld(esmPath.u8string(), world, error, "TestTerrain");
        CHECK(loaded);
        if (!loaded)
            std::fprintf(stderr, "terrain load error: %s\n", error.c_str());
        CHECK(world.cell.exterior);
        CHECK(world.cell.editorId == "TestTerrain");
        CHECK(world.cell.gridX == 0 && world.cell.gridY == 0);
        CHECK(world.streamedCells.size() == 1);
        CHECK(world.terrainCells == 1);
        CHECK(!world.hasWater);
        CHECK(world.models.size() == 1);
        if (world.models.size() == 1) {
            const NifModel &nif = world.models[0].nif;
            CHECK(nif.vertexCount == 4225);
            CHECK(nif.triangleCount == 8192);
            CHECK(nif.vertices.size() == 4225);
            CHECK(nif.indices.size() == 8192u * 3u);
            CHECK_NEAR(nif.vertices[0].px, 0.0f, 1e-4);
            CHECK_NEAR(nif.vertices[0].py, 0.80f, 1e-4);
            CHECK_NEAR(nif.vertices[0].pz, 0.0f, 1e-4);
            const NifVertex &center = nif.vertices[32u + 32u * 65u];
            CHECK_NEAR(center.px, 40.96f, 1e-3);
            CHECK_NEAR(center.py, 5.92f, 1e-3);
            CHECK_NEAR(center.pz, -40.96f, 1e-3);
            CHECK_NEAR(center.ny, 1.0f, 1e-4);
            CHECK_NEAR(center.r, 64.0f / 255.0f, 1e-4);
            CHECK_NEAR(center.g, 128.0f / 255.0f, 1e-4);
            CHECK_NEAR(center.b, 32.0f / 255.0f, 1e-4);
        }
        // Half a vertex step from the center: height = (10 + 32.5 + 32.5) * 8 = 600 game units = 6.0 m.
        const RayHit hit = world.physics.CastRay({41.6f, 20.0f, -41.6f}, {0.0f, -30.0f, 0.0f});
        CHECK(hit.hit);
        CHECK_NEAR(hit.point.y, 6.0f, 0.03);
        CHECK(hit.normal.y > 0.99f);

        CHECK(VerifyCellPlayer(world, error));
        if (!error.empty())
            std::fprintf(stderr, "terrain verify error: %s\n", error.c_str());
        const CharacterState st = world.physics.GetCharacterState(world.player);
        CHECK(st.onGround);
        CHECK_NEAR(st.position.x, 40.96f, 0.1);
        CHECK_NEAR(st.position.z, -40.96f, 0.1);
        CHECK_NEAR(st.position.y, 5.92f, 0.12);
        std::printf("Terrain mesh: verts=4225 tris=8192 rayHitY=%.3f spawnY=%.3f grounded=1 water=0\n",
                    hit.point.y, st.position.y);
    }

    // Neighbor terrain below sea level enables the water plane.
    {
        Bytes esm;
        AppendTes3Header(esm);
        AddTes3CellRecord(esm, "TestTerrain", 0x46, 0, 0, {});
        AddTes3CellRecord(esm, "Neighbor", 0x46, 1, 0, {});
        AddTes3Land(esm, 0, 0, 10.0f, false, false); // no VCLR -> default tint, computed normals
        AddTes3Land(esm, 1, 0, -140.0f, false, false);
        const std::filesystem::path esmPath = tempDir / "terrain_water.esm";
        CHECK(WriteBytes(esmPath, esm.b));

        GameWorld world;
        std::string error;
        const bool loaded = LoadGameWorld(esmPath.u8string(), world, error, "TestTerrain");
        CHECK(loaded);
        if (!loaded)
            std::fprintf(stderr, "water terrain load error: %s\n", error.c_str());
        CHECK(world.streamedCells.size() == 2);
        CHECK(world.terrainCells == 2);
        CHECK(world.hasWater);
        bool foundBelowSea = false;
        bool defaultColorOk = true;
        for (const GameModel &model : world.models) {
            if (model.relativePath.find("__terrain__:1,0") != std::string::npos) {
                for (const NifVertex &v : model.nif.vertices)
                    if (v.py < -0.5f)
                        foundBelowSea = true;
            }
            if (model.relativePath.find("__terrain__:0,0") != std::string::npos) {
                if (model.nif.vertices.empty())
                    defaultColorOk = false;
                else {
                    const NifVertex &v = model.nif.vertices[0];
                    defaultColorOk = std::fabs(v.r - 0.36f) < 1e-4f && std::fabs(v.g - 0.46f) < 1e-4f &&
                                     std::fabs(v.b - 0.27f) < 1e-4f;
                }
            }
        }
        CHECK(foundBelowSea);
        CHECK(defaultColorOk);
        std::printf("Terrain water: streamed=2 terrain_cells=2 water=1 belowSeaVertex=1 defaultTint=ok\n");
    }
}

void TestStreaming3x3(const std::filesystem::path &tempDir)
{
    const std::filesystem::path dataDir = tempDir / "streaming";
    const std::vector<uint8_t> quadNif = BuildQuadNif4();
    CHECK(WriteBytes(dataDir / "meshes" / "test" / "floor.nif", quadNif));

    Bytes esm;
    AppendTes3Header(esm);
    AddTes3Object(esm, "STAT", "FloorStat", "Floor", "meshes\\test\\floor.nif");
    for (int32_t gy = -1; gy <= 1; ++gy) {
        for (int32_t gx = -1; gx <= 2; ++gx) {
            if (gx == 2 && gy == 1)
                continue; // missing cell must be skipped cleanly
            const std::string name = "Cell_" + std::to_string(gx) + "_" + std::to_string(gy);
            const float cx = static_cast<float>(gx) * 8192.0f + 4096.0f;
            const float cy = static_cast<float>(gy) * 8192.0f + 4096.0f;
            AddTes3CellRecord(esm, name.c_str(), 0x46, gx, gy, {MakeTes3Ref(1, "FloorStat", cx, cy, 0.0f)});
        }
    }
    const std::filesystem::path esmPath = dataDir / "stream.esm";
    CHECK(WriteBytes(esmPath, esm.b));

    GameWorld world;
    std::string error;
    const bool loaded = LoadGameWorld(esmPath.u8string(), world, error, "Cell_0_0");
    CHECK(loaded);
    if (!loaded)
        std::fprintf(stderr, "streaming load error: %s\n", error.c_str());
    CHECK(world.cell.exterior);
    CHECK(world.cell.editorId == "Cell_0_0");
    CHECK(world.cell.gridX == 0 && world.cell.gridY == 0);
    CHECK(world.streamedCells.size() == 9);
    CHECK(world.cell.instances.size() == 9);
    CHECK(world.staticBodies == 9);
    CHECK(world.FindStreamedCell(-1, -1) != nullptr && world.FindStreamedCell(1, 1) != nullptr);
    const auto centerEngine = [](int32_t gx, int32_t gy) {
        return Vec3{static_cast<float>(gx) * 81.92f + 40.96f, 0.0f, -(static_cast<float>(gy) * 81.92f + 40.96f)};
    };
    CHECK(world.physics.CastRay({centerEngine(0, 0).x, 1.0f, centerEngine(0, 0).z}, {0.0f, -3.0f, 0.0f}).hit);
    CHECK(world.physics.CastRay({centerEngine(-1, -1).x, 1.0f, centerEngine(-1, -1).z}, {0.0f, -3.0f, 0.0f}).hit);

    const Vec3 playerBefore = world.physics.GetCharacterState(world.player).position;
    bool changed = false;
    error.clear();
    CHECK(StreamExteriorWindow(world, 1, 0, changed, error));
    CHECK(changed);
    if (!error.empty())
        std::fprintf(stderr, "stream shift error: %s\n", error.c_str());
    CHECK(world.streamedCells.size() == 8); // (2,1) is missing; total stays <= 9
    CHECK(world.FindStreamedCell(-1, -1) == nullptr);
    CHECK(world.FindStreamedCell(-1, 0) == nullptr);
    CHECK(world.FindStreamedCell(-1, 1) == nullptr);
    CHECK(world.FindStreamedCell(0, 0) != nullptr); // retained cell
    CHECK(world.FindStreamedCell(2, 0) != nullptr); // newly loaded neighbor
    CHECK(world.FindStreamedCell(2, -1) != nullptr);
    CHECK(world.FindStreamedCell(2, 1) == nullptr);
    CHECK(world.cell.editorId == "Cell_1_0");
    CHECK(world.cell.gridX == 1 && world.cell.gridY == 0);
    CHECK(world.cell.instances.size() == 8);
    CHECK(world.staticBodies == 8);
    CHECK(!world.physics.CastRay({centerEngine(-1, 0).x, 1.0f, centerEngine(-1, 0).z}, {0.0f, -3.0f, 0.0f}).hit);
    CHECK(world.physics.CastRay({centerEngine(2, 0).x, 1.0f, centerEngine(2, 0).z}, {0.0f, -3.0f, 0.0f}).hit);
    CHECK(world.physics.CastRay({centerEngine(0, 0).x, 1.0f, centerEngine(0, 0).z}, {0.0f, -3.0f, 0.0f}).hit);
    const Vec3 playerAfter = world.physics.GetCharacterState(world.player).position;
    CHECK_NEAR(playerAfter.x, playerBefore.x, 1e-5);
    CHECK_NEAR(playerAfter.z, playerBefore.z, 1e-5);

    // Re-centering on the same grid is a no-op.
    changed = true;
    error.clear();
    CHECK(StreamExteriorWindow(world, 1, 0, changed, error));
    CHECK(!changed);

    // GameSession::Update slides the window when the player crosses a cell boundary.
    {
        GameSession session;
        error.clear();
        CHECK(session.Initialize(esmPath.u8string(), &error, "Cell_0_0"));
        if (!error.empty())
            std::fprintf(stderr, "session streaming init error: %s\n", error.c_str());
        CHECK(session.CellEditorId() == "Cell_0_0");
        const uint64_t rev0 = session.WorldRevision();
        const Vec3 target = centerEngine(1, 0);
        session.SetPlayerPosition({target.x, 0.05f, target.z});
        session.Update(0.016f);
        CHECK(session.CellEditorId() == "Cell_1_0");
        CHECK(session.WorldRevision() > rev0);
        CHECK(session.World().cell.gridX == 1 && session.World().cell.gridY == 0);
        CHECK(session.World().streamedCells.size() <= 9);
        CHECK(session.World().streamedCells.size() == 8);
        CHECK(session.World().FindStreamedCell(-1, 0) == nullptr);
        CHECK(session.World().FindStreamedCell(2, 0) != nullptr);
    }
    // Async streaming: background preparation, main-thread commit, cancellation.
    {
        GameWorld asyncWorld;
        error.clear();
        CHECK(LoadGameWorld(esmPath.u8string(), asyncWorld, error, "Cell_0_0"));
        bool ach = false;
        error.clear();
        CHECK(StreamExteriorWindowAsync(asyncWorld, 1, 0, ach, error));
        FlushExteriorWindowAsync(asyncWorld, 1, 0, ach, error);
        CHECK(error.empty());
        CHECK(asyncWorld.cell.gridX == 1 && asyncWorld.cell.gridY == 0);
        CHECK(asyncWorld.FindStreamedCell(2, 0) != nullptr);
        CHECK(asyncWorld.FindStreamedCell(-1, 0) == nullptr);
        CHECK(asyncWorld.cell.instances.size() == 8);
        const size_t committedBefore = AsyncStreamCommittedCount(asyncWorld);
        CHECK(committedBefore > 0);
        // Repeated commit must not double-spawn.
        StreamExteriorWindowAsync(asyncWorld, 1, 0, ach, error);
        CHECK(asyncWorld.cell.instances.size() == 8);
        CHECK(AsyncStreamCommittedCount(asyncWorld) == committedBefore);

        // Request a far window, then immediately return: pending jobs outside the new
        // window must be cancelled/dropped.
        GameWorld cancelWorld;
        error.clear();
        CHECK(LoadGameWorld(esmPath.u8string(), cancelWorld, error, "Cell_0_0"));
        bool cch = false;
        StreamExteriorWindowAsync(cancelWorld, 2, 0, cch, error);
        StreamExteriorWindowAsync(cancelWorld, 0, 0, cch, error);
        CHECK(AsyncStreamCancelledCount(cancelWorld) > 0);
        // The far cells were cancelled, so they never commit.
        FlushExteriorWindowAsync(cancelWorld, 0, 0, cch, error);
        CHECK(cancelWorld.FindStreamedCell(2, 0) == nullptr);
        CHECK(cancelWorld.FindStreamedCell(3, 0) == nullptr);

        // Reload safety: LoadGameWorld resets the async streamer before replacing the ESM,
        // and destroying a world with in-flight jobs stops the worker without touching freed data.
        error.clear();
        CHECK(LoadGameWorld(esmPath.u8string(), asyncWorld, error, "Cell_0_0"));
        CHECK(asyncWorld.cell.gridX == 0 && asyncWorld.cell.gridY == 0);
        CHECK(AsyncStreamPendingCount(asyncWorld) == 0 && AsyncStreamReadyCount(asyncWorld) == 0);
        {
            GameWorld tearDown;
            error.clear();
            CHECK(LoadGameWorld(esmPath.u8string(), tearDown, error, "Cell_0_0"));
            bool tch = false;
            StreamExteriorWindowAsync(tearDown, 2, 0, tch, error);
            CHECK(AsyncStreamPendingCount(tearDown) + AsyncStreamReadyCount(tearDown) > 0 ||
                  AsyncStreamCommittedCount(tearDown) > 0);
        }
    }
    std::printf("3x3 streaming: initial=9 shift(1,0)=8 unloaded=(-1,-1..1) loaded=(2,-1..0) missing(2,1)=skipped "
                "sessionUpdate=ok\n");
}

void TestDodtExactGridTeleport(const std::filesystem::path &tempDir)
{
    const std::filesystem::path dataDir = tempDir / "dodt_grid";
    const std::vector<uint8_t> quadNif = BuildQuadNif4();
    CHECK(WriteBytes(dataDir / "meshes" / "test" / "floor.nif", quadNif));

    Bytes esm;
    AppendTes3Header(esm);
    AddTes3Object(esm, "STAT", "FloorStat", "Floor", "meshes\\test\\floor.nif");
    AddTes3Object(esm, "DOOR", "TestDoor", "Door", "meshes\\test\\floor.nif");
    {
        const float dx = 5.0f * 8192.0f + 4096.0f;
        const float dy = 5.0f * 8192.0f + 4096.0f;
        AddTes3CellRecord(esm, "StartCell", 0x1, 0, 0,
                          {MakeTes3Ref(1, "FloorStat", 0, 0, 0), MakeTes3DoorRef(2, "TestDoor", 200, 0, 0, nullptr,
                                                                                  dx, dy, 50.0f, 0.0f)});
    }
    // Two same-named exterior cells at different grids; the DODT target must pick (5,5).
    AddTes3CellRecord(esm, "DupExterior", 0x46, 0, 0, {MakeTes3Ref(1, "FloorStat", 4096, 4096, 0)});
    AddTes3CellRecord(esm, "DupExterior", 0x46, 5, 5, {MakeTes3Ref(1, "FloorStat", 45056, 45056, 0)});
    const std::filesystem::path esmPath = dataDir / "dodt_grid.esm";
    CHECK(WriteBytes(esmPath, esm.b));

    GameSession session;
    std::string error;
    CHECK(session.Initialize(esmPath.u8string(), &error, "StartCell"));
    if (!error.empty())
        std::fprintf(stderr, "dodt init error: %s\n", error.c_str());
    CHECK(session.CellEditorId() == "StartCell");
    error.clear();
    CHECK(session.TeleportThroughDoor("TestDoor#2", &error));
    if (!error.empty())
        std::fprintf(stderr, "dodt teleport error: %s\n", error.c_str());
    CHECK(session.CellEditorId() == "DupExterior");
    CHECK(session.World().cell.exterior);
    CHECK(session.World().cell.gridX == 5 && session.World().cell.gridY == 5);
    CHECK(session.World().streamedCells.size() == 1);
    CHECK(session.World().FindStreamedCell(5, 5) != nullptr);
    CHECK(session.World().FindStreamedCell(0, 0) == nullptr);
    CharacterInput idle;
    for (int i = 0; i < 30; ++i) {
        session.World().physics.SetCharacterInput(session.World().player, idle);
        session.World().physics.StepFixed();
    }
    const CharacterState st = session.World().physics.GetCharacterState(session.World().player);
    CHECK(st.onGround);
    CHECK_NEAR(st.position.x, 450.56, 0.5);
    CHECK_NEAR(st.position.z, -450.56, 0.5);
    std::printf("DODT exact grid: 'TestDoor#2' -> DupExterior grid=(%d,%d) spawn=(%.2f,%.2f,%.2f) grounded=1\n",
                session.World().cell.gridX, session.World().cell.gridY, st.position.x, st.position.y,
                st.position.z);
}

void TestNpcPlaceholderAndRnam(const std::filesystem::path &tempDir)
{
    const std::filesystem::path dataDir = tempDir / "npc_fallback";
    const std::vector<uint8_t> quadNif = BuildQuadNif4();
    CHECK(WriteBytes(dataDir / "meshes" / "test" / "floor.nif", quadNif));

    Bytes esm;
    AppendTes3Header(esm);
    AddTes3Object(esm, "STAT", "FloorStat", "Floor", "meshes\\test\\floor.nif");
    AddTes3Object(esm, "NPC_", "TestNpc", "Test NPC", "", "Dark Elf");
    AddTes3Object(esm, "CREA", "TestCreature", "Test Creature", "meshes\\test\\floor.nif", "Kwama");
    AddTes3CellRecord(esm, "NpcCell", 0x1, 0, 0,
                      {MakeTes3Ref(1, "FloorStat", 0, 0, 0), MakeTes3Ref(2, "TestNpc", 100, 0, 0),
                       MakeTes3Ref(3, "TestCreature", 200, 0, 0)});

    EsmPlugin parsed;
    std::string error;
    CHECK(EsmReader::Parse(esm.b.data(), esm.b.size(), parsed, error));
    bool npcOk = false, creaOk = false;
    for (const EsmObject &obj : parsed.objects) {
        if (obj.editorId == "TestNpc") {
            npcOk = obj.type == "NPC_" && obj.fullName == "Test NPC" && obj.modelPath.empty() &&
                    obj.raceEditorId == "Dark Elf";
        }
        if (obj.editorId == "TestCreature")
            creaOk = obj.type == "CREA" && obj.modelPath == "meshes\\test\\floor.nif";
    }
    CHECK(npcOk);
    CHECK(creaOk);

    const std::filesystem::path esmPath = dataDir / "npc.esm";
    CHECK(WriteBytes(esmPath, esm.b));
    {
        GameWorld world;
        error.clear();
        const bool loaded = LoadGameWorld(esmPath.u8string(), world, error, "NpcCell");
        CHECK(loaded);
        if (!loaded)
            std::fprintf(stderr, "npc load error: %s\n", error.c_str());
        CHECK(world.resolvedRefCount == 3);
        CHECK(world.cell.instances.size() == 3);
        CHECK(world.placeholderNpcs == 1);
        bool npcFound = false, creaFound = false;
        for (const GameInstance &inst : world.cell.instances) {
            if (inst.modelIndex >= world.models.size())
                continue;
            const GameModel &model = world.models[inst.modelIndex];
            if (inst.baseType == "NPC_") {
                npcFound = true;
                CHECK(model.relativePath.rfind("__npc_placeholder__:", 0) == 0);
                CHECK(model.nif.vertices.size() >= 100);
                CHECK(model.nif.shapeCount == 1);
                CHECK(inst.body.IsValid());
            } else if (inst.baseType == "CREA") {
                creaFound = true;
                CHECK(model.relativePath == "meshes\\test\\floor.nif");
            }
        }
        CHECK(npcFound && creaFound);
    }
    {
        GameSession session;
        error.clear();
        CHECK(session.Initialize(esmPath.u8string(), &error, "NpcCell"));
        if (!error.empty())
            std::fprintf(stderr, "npc session init error: %s\n", error.c_str());
        CHECK(session.Npcs().size() == 1);
        if (!session.Npcs().empty()) {
            CHECK(session.Npcs()[0].name == "Test NPC");
            CHECK(session.Npcs()[0].alive);
        }
        Vec3 npcPos{};
        for (const GameInstance &inst : session.World().cell.instances) {
            if (inst.baseType == "NPC_") {
                npcPos = inst.position;
                break;
            }
        }
        session.SetPlayerPosition(npcPos);
        CHECK(session.Interact());
        CHECK(session.Dialogue().active);
        CHECK(session.Dialogue().npcName == "Test NPC");
        CHECK(session.Interact());
        CHECK(!session.Dialogue().active);
        std::printf("NPC fallback: RNAM='%s' placeholder=ok CREA_MODL=ok npcs=%zu interactable=ok\n",
                    "Dark Elf", session.Npcs().size());
    }
}

void TestCreatureColliderBounds()
{
    // CREA colliders derive from real mesh bounds instead of the old 0.45 x 0.55 x 0.45 box.
    NifModel tall;
    NifVertex v0{};
    v0.px = -0.2f; v0.py = 0.0f; v0.pz = -0.3f;
    NifVertex v1 = v0;
    v1.px = 0.2f; v1.py = 1.8f; v1.pz = 0.3f;
    tall.vertices = {v0, v1};
    Vec3 halfExtents{0.45f, 0.55f, 0.45f};
    float centerY = 0.55f;
    CHECK(ComputeCreatureColliderBounds(tall, 1.0f, halfExtents, centerY));
    CHECK_NEAR(halfExtents.x, 0.2, 1e-4);
    CHECK_NEAR(halfExtents.y, 0.9, 1e-4);
    CHECK_NEAR(halfExtents.z, 0.3, 1e-4);
    CHECK_NEAR(centerY, 0.9, 1e-4);

    NifModel wide;
    NifVertex w0{};
    w0.px = -1.25f; w0.py = 0.25f; w0.pz = -0.6f;
    NifVertex w1 = w0;
    w1.px = 1.25f; w1.py = 0.85f; w1.pz = 0.6f;
    wide.vertices = {w0, w1};
    Vec3 wideHalf{0.45f, 0.55f, 0.45f};
    float wideCenterY = 0.55f;
    CHECK(ComputeCreatureColliderBounds(wide, 1.0f, wideHalf, wideCenterY));
    CHECK_NEAR(wideHalf.x, 1.25, 1e-4);
    CHECK_NEAR(wideHalf.y, 0.3, 1e-4);
    CHECK_NEAR(wideHalf.z, 0.6, 1e-4);
    CHECK(wideHalf.x > halfExtents.x * 4.0f);
    CHECK(std::fabs(wideHalf.y - halfExtents.y) > 0.4f);
    CHECK_NEAR(wideCenterY, 0.55, 1e-4);

    // Empty mesh leaves caller defaults untouched.
    NifModel empty;
    Vec3 unchanged{0.45f, 0.55f, 0.45f};
    float unchangedCenter = 0.55f;
    CHECK(!ComputeCreatureColliderBounds(empty, 2.0f, unchanged, unchangedCenter));
    CHECK_NEAR(unchanged.x, 0.45, 1e-5);
    CHECK_NEAR(unchangedCenter, 0.55, 1e-5);
    std::printf("CREA collider bounds: tall=(%.2f,%.2f,%.2f) wide=(%.2f,%.2f,%.2f) defaults=ok\n",
                halfExtents.x, halfExtents.y, halfExtents.z, wideHalf.x, wideHalf.y, wideHalf.z);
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
        std::printf("Morrowind M10 smoke: skipped (no licensed local Morrowind install detected)\n");
        return;
    }
    const std::filesystem::path dataDir = std::filesystem::u8path(mwInstall->dataPath);
    const std::filesystem::path realEsm = dataDir / "Morrowind.esm";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(realEsm, ec)) {
        std::printf("Morrowind M10 smoke: skipped (licensed install has no Morrowind.esm)\n");
        return;
    }

    GameWorld world;
    std::string error;
    const bool loaded = LoadGameWorld(realEsm.u8string(), world, error, "Seyda Neen");
    CHECK(loaded);
    if (!loaded)
        std::fprintf(stderr, "real Seyda Neen M10 load error: %s\n", error.c_str());
    if (loaded) {
        CHECK(world.cell.editorId == "Seyda Neen");
        CHECK(world.cell.exterior);
        CHECK(world.cell.gridX == -2 && world.cell.gridY == -9);
        CHECK(world.streamedCells.size() == 9);
        CHECK(world.terrainCells == 9);
        CHECK(world.hasWater);
        CHECK(world.esmRefCount > 300);
        CHECK(world.resolvedRefCount > 290);
        CHECK(world.skippedRefCount <= 20);
        CHECK(world.placeholderNpcs + world.assembledNpcs >= 12);
        CHECK(world.assembledNpcs >= 12);
        CHECK(world.modelErrors.empty());
        CHECK(VerifyCellPlayer(world, error));
        if (!error.empty())
            std::fprintf(stderr, "real Seyda Neen verify error: %s\n", error.c_str());
        const CharacterState st = world.physics.GetCharacterState(world.player);
        CHECK(st.onGround);
        CHECK_NEAR(st.position.x, -122.88, 1.0);
        CHECK_NEAR(st.position.z, 696.32, 1.0);
        CHECK_NEAR(st.position.y, 0.72, 0.15);
        const RayHit terrainHit = world.physics.CastRay({st.position.x, st.position.y + 5.0f, st.position.z},
                                                        {0.0f, -12.0f, 0.0f});
        CHECK(terrainHit.hit);
        CHECK_NEAR(terrainHit.point.y, 0.72, 0.15);

        size_t activeNpcs = 0;
        bool npcModelsOk = true;
        for (const GameInstance &inst : world.cell.instances) {
            if (!world.IsInActiveCell(inst) || inst.baseType != "NPC_")
                continue;
            ++activeNpcs;
            if (inst.assembledCharacter) {
                const CharacterInstance *ci = world.FindCharacterForInstance(inst);
                if (ci == nullptr || ci->modelIndex >= world.characterModels.size() ||
                    world.characterModels[ci->modelIndex].mesh.vertices.empty())
                    npcModelsOk = false;
            } else if (inst.modelIndex >= world.models.size())
                npcModelsOk = false;
            else if (world.models[inst.modelIndex].nif.vertices.empty())
                npcModelsOk = false;
        }
        CHECK(activeNpcs >= 12);
        CHECK(npcModelsOk);
        const double wsBefore = WorkingSetMb();
        CHECK(wsBefore < 1024.0);
        std::printf("Morrowind exterior: grid=(-2,-9) streamed=%zu terrain=%zu water=1 activeRefs=%zu "
                    "activeResolved=%zu skipped=%zu placeholderNpcs=%zu activeNpcs=%zu models=%zu spawn=(%.2f,%.2f,%.2f) "
                    "terrainHitY=%.2f grounded=1 modelErrors=0 working_set_mb=%.1f\n",
                    world.streamedCells.size(), world.terrainCells, world.esmRefCount, world.resolvedRefCount,
                    world.skippedRefCount, world.placeholderNpcs, activeNpcs, world.models.size(), st.position.x,
                    st.position.y, st.position.z, terrainHit.point.y, wsBefore);

        // Live streaming across one boundary: unload west column, load east column.
        bool changed = false;
        error.clear();
        CHECK(StreamExteriorWindow(world, -1, -9, changed, error));
        CHECK(changed);
        if (!error.empty())
            std::fprintf(stderr, "real streaming error: %s\n", error.c_str());
        CHECK(world.streamedCells.size() <= 9);
        CHECK(world.streamedCells.size() == 9);
        CHECK(world.FindStreamedCell(-3, -9) == nullptr);
        CHECK(world.FindStreamedCell(0, -9) != nullptr);
        CHECK(world.cell.gridX == -1 && world.cell.gridY == -9);
        CHECK(world.terrainCells == 9);
        CHECK(world.hasWater);
        std::printf("Morrowind streaming: (-2,-9) -> (-1,-9) streamed=%zu terrain=%zu unloaded=(-3,-9) "
                    "loaded=(0,-9) modelErrors=%zu working_set_mb=%.1f\n",
                    world.streamedCells.size(), world.terrainCells, world.modelErrors.size(), WorkingSetMb());
    }

    // Census office NPC placeholders are visible and interactable.
    {
        GameSession session;
        error.clear();
        CHECK(session.Initialize(realEsm.u8string(), &error, "Seyda Neen, Census and Excise Office"));
        if (!error.empty())
            std::fprintf(stderr, "real Census session init error: %s\n", error.c_str());
        if (session.IsInitialized()) {
            CHECK(session.Npcs().size() >= 3);
            std::string npcName;
            Vec3 npcPos{};
            bool foundNpc = false;
            for (const GameInstance &inst : session.World().cell.instances) {
                if (!session.World().IsInActiveCell(inst) || inst.baseType != "NPC_")
                    continue;
                if (inst.assembledCharacter && session.World().FindCharacterForInstance(inst) != nullptr) {
                    npcPos = inst.position;
                    foundNpc = true;
                    break;
                }
                if (inst.modelIndex < session.World().models.size() &&
                    session.World().models[inst.modelIndex].relativePath.rfind("__npc_placeholder__:", 0) == 0) {
                    npcPos = inst.position;
                    foundNpc = true;
                    break;
                }
            }
            CHECK(foundNpc);
            for (const NpcSnapshot &npc : session.Npcs()) {
                if (npc.alive && !npc.name.empty()) {
                    npcName = npc.name;
                    break;
                }
            }
            CHECK(!npcName.empty());
            if (foundNpc) {
                session.SetPlayerPosition(npcPos);
                const bool talked = session.Interact();
                CHECK(talked);
                CHECK(session.Dialogue().active);
                CHECK(!session.Dialogue().npcName.empty());
                std::printf("Morrowind Census NPCs: npcs=%zu first='%s' placeholderVisible=1 interactable=1\n",
                            session.Npcs().size(), session.Dialogue().npcName.c_str());
                session.EndDialogue();
            }
        }
    }
}

} // namespace

int main()
{
    const std::filesystem::path tempDir = std::filesystem::temp_directory_path() / "openck_m10_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    TestLandParsing(tempDir);
    PhysicsWorld::InitializeJolt();
    TestTerrainMeshAndCollision(tempDir);
    TestStreaming3x3(tempDir);
    TestDodtExactGridTeleport(tempDir);
    TestNpcPlaceholderAndRnam(tempDir);
    TestCreatureColliderBounds();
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
