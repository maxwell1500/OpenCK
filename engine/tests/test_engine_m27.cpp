// Standalone M27 test (no QtTest): distant terrain LOD ring on a synthetic 7x7
// TES5 WRLD (9 high-res cells, 9x9 lazy LAND tiles outside radius 1, incremental
// shift prune/load, zero Jolt bodies for LOD) plus conditional live Skyrim SE
// Riverwood and Morrowind Seyda Neen LOD smokes.
#include "io/EsmReader.hpp"
#include "render/GameWorld.hpp"
#include "security/OwnershipGuard.hpp"
#include "PhysicsWorld.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#endif

using namespace openck;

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

double WorkingSetMb()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
        return double(counters.WorkingSetSize) / (1024.0 * 1024.0);
#endif
    return 0.0;
}

std::string EnvString(const char *name)
{
#ifdef _WIN32
    char *value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&value, &length, name) == 0 && value != nullptr) {
        std::string out(value);
        std::free(value);
        return out;
    }
    return {};
#else
    const char *value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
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
    void ZStr(const std::string &s)
    {
        Str(s);
        U8(0);
    }
    void Append(const Bytes &other) { b.insert(b.end(), other.b.begin(), other.b.end()); }
    void Zeros(size_t n) { b.insert(b.end(), n, 0); }
};

bool WriteBytes(const std::filesystem::path &path, const Bytes &bytes)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out.write(reinterpret_cast<const char *>(bytes.b.data()), static_cast<std::streamsize>(bytes.b.size()));
    return static_cast<bool>(out);
}

std::array<uint8_t, 4> LabelTag(const char *tag)
{
    return {uint8_t(tag[0]), uint8_t(tag[1]), uint8_t(tag[2]), uint8_t(tag[3])};
}

std::array<uint8_t, 4> LabelId(uint32_t id)
{
    return {uint8_t(id & 0xff), uint8_t((id >> 8) & 0xff), uint8_t((id >> 16) & 0xff), uint8_t((id >> 24) & 0xff)};
}

std::array<uint8_t, 4> LabelXY(int16_t x, int16_t y)
{
    const uint16_t ux = static_cast<uint16_t>(x);
    const uint16_t uy = static_cast<uint16_t>(y);
    return {uint8_t(ux & 0xff), uint8_t(ux >> 8), uint8_t(uy & 0xff), uint8_t(uy >> 8)};
}

Bytes MakeGrup(const std::array<uint8_t, 4> &label, uint32_t groupType, const Bytes &children)
{
    Bytes out;
    out.Str("GRUP");
    out.U32(static_cast<uint32_t>(24 + children.b.size()));
    out.Raw(label.data(), 4);
    out.U32(groupType);
    out.Zeros(8);
    out.Append(children);
    return out;
}

Bytes ZlibCompress(const Bytes &input)
{
    uLongf bound = compressBound(static_cast<uLong>(input.b.size()));
    Bytes out;
    out.b.resize(static_cast<size_t>(bound));
    uLongf destLen = bound;
    const int rc = compress(out.b.data(), &destLen, input.b.data(), static_cast<uLong>(input.b.size()));
    if (rc != Z_OK) {
        out.b.clear();
        return out;
    }
    out.b.resize(static_cast<size_t>(destLen));
    return out;
}

Bytes CompressEsmPayload(const Bytes &plain)
{
    Bytes out;
    out.U32(static_cast<uint32_t>(plain.b.size()));
    out.Append(ZlibCompress(plain));
    return out;
}

Bytes MakeSub(const std::string &tag, const Bytes &body)
{
    Bytes out;
    out.Str(tag);
    out.U16(static_cast<uint16_t>(body.b.size()));
    out.Append(body);
    return out;
}

Bytes MakeSubStr(const std::string &tag, const std::string &text)
{
    Bytes body;
    body.ZStr(text);
    return MakeSub(tag, body);
}

Bytes MakeSubU8(const std::string &tag, uint8_t v)
{
    Bytes body;
    body.U8(v);
    return MakeSub(tag, body);
}

Bytes MakeSubU32(const std::string &tag, uint32_t v)
{
    Bytes body;
    body.U32(v);
    return MakeSub(tag, body);
}

Bytes MakeSubF32(const std::string &tag, float v)
{
    Bytes body;
    body.F32(v);
    return MakeSub(tag, body);
}

Bytes MakeRecord(const std::string &type, uint32_t formId, uint32_t flags, const Bytes &payload,
                 uint16_t version = 44)
{
    Bytes out;
    out.Str(type);
    out.U32(static_cast<uint32_t>(payload.b.size()));
    out.U32(flags);
    out.U32(formId);
    out.U32(0);
    out.U16(version);
    out.U16(0);
    out.Append(payload);
    return out;
}

Bytes MakeTes4HeaderPayload()
{
    Bytes hedr;
    hedr.F32(1.7f);
    hedr.U32(0);
    hedr.U32(0x800);
    Bytes payload;
    payload.Append(MakeSub("HEDR", hedr));
    return payload;
}

constexpr int kTes4Grid = 33;
constexpr uint32_t kLtexFormId = 0x200;
constexpr uint32_t kTxstFormId = 0x100;
constexpr uint32_t kWorldspaceFormId = 0x3c;

Bytes MakeVnmlBody()
{
    Bytes body;
    for (int i = 0; i < kTes4Grid * kTes4Grid; ++i) {
        body.U8(0);
        body.U8(0);
        body.U8(127);
    }
    return body;
}

// Height at vertex (x, y) = (offset + y + x) * 8 game units.
Bytes MakeVhgtBody(float offset)
{
    Bytes body;
    body.F32(offset);
    for (int y = 0; y < kTes4Grid; ++y) {
        for (int x = 0; x < kTes4Grid; ++x)
            body.U8(static_cast<uint8_t>(int8_t((y == 0 && x == 0) ? 0 : 1)));
    }
    body.Zeros(3);
    return body;
}

Bytes MakeVclrBody()
{
    Bytes body;
    for (int i = 0; i < kTes4Grid * kTes4Grid; ++i) {
        body.U8(64);
        body.U8(128);
        body.U8(32);
    }
    return body;
}

Bytes MakeDataBody(uint32_t flags)
{
    Bytes body;
    body.U32(flags);
    return body;
}

Bytes MakeBtxtBody(uint8_t quadrant, uint32_t formId)
{
    Bytes body;
    body.U32(formId);
    body.U8(quadrant);
    body.U8(0xff);
    body.U8(0xff);
    body.U8(0xff);
    return body;
}

Bytes MakeAtxtBody(uint8_t quadrant, uint8_t layer, uint32_t formId)
{
    Bytes body;
    body.U32(formId);
    body.U8(quadrant);
    body.U8(0x86);
    body.U8(layer);
    body.U8(0);
    return body;
}

Bytes MakeVtxtBody(const std::vector<uint16_t> &positions, const std::vector<float> &opacities)
{
    Bytes body;
    for (size_t i = 0; i < positions.size(); ++i) {
        body.U16(positions[i]);
        body.U16(0);
        body.F32(opacities[i]);
    }
    return body;
}

Bytes BuildTes4LandPayload(float offset)
{
    Bytes payload;
    payload.Append(MakeSub("DATA", MakeDataBody(4)));
    payload.Append(MakeSub("VNML", MakeVnmlBody()));
    payload.Append(MakeSub("VHGT", MakeVhgtBody(offset)));
    payload.Append(MakeSub("VCLR", MakeVclrBody()));
    for (uint8_t q = 0; q < 4; ++q)
        payload.Append(MakeSub("BTXT", MakeBtxtBody(q, kLtexFormId)));
    payload.Append(MakeSub("ATXT", MakeAtxtBody(0, 1, kLtexFormId)));
    payload.Append(MakeSub("VTXT", MakeVtxtBody({0, 17, 288}, {0.25f, 0.5f, 0.75f})));
    return payload;
}

// 7x7 TES5 exterior grid (-3..3 x -3..3), every cell has a compressed 33x33 LAND.
Bytes BuildSevenBySevenPlugin()
{
    Bytes out;
    out.Append(MakeRecord("TES4", 0, 0, MakeTes4HeaderPayload()));

    Bytes ltexPayload;
    ltexPayload.Append(MakeSubStr("EDID", "TestLtex"));
    ltexPayload.Append(MakeSubU32("TNAM", kTxstFormId));
    out.Append(MakeGrup(LabelTag("LTEX"), 0, MakeRecord("LTEX", kLtexFormId, 0, ltexPayload)));

    Bytes txstPayload;
    txstPayload.Append(MakeSubStr("EDID", "TestTxst"));
    txstPayload.Append(MakeSubStr("TX00", "test\\ground.dds"));
    out.Append(MakeGrup(LabelTag("TXST"), 0, MakeRecord("TXST", kTxstFormId, 0, txstPayload)));

    Bytes wrldPayload;
    wrldPayload.Append(MakeSubStr("EDID", "Tamriel"));
    Bytes dnam;
    dnam.F32(-27000.0f);
    dnam.F32(-14000.0f);
    wrldPayload.Append(MakeSub("DNAM", dnam));
    wrldPayload.Append(MakeSubF32("NAM4", -14000.0f));

    Bytes subblockChildren;
    for (int32_t gy = -3; gy <= 3; ++gy) {
        for (int32_t gx = -3; gx <= 3; ++gx) {
            const int idx = (gy + 3) * 7 + (gx + 3);
            const uint32_t cellFormId = 0x1000u + static_cast<uint32_t>(idx);
            const std::string edid = "TestCell_" + std::to_string(gx) + "_" + std::to_string(gy);
            Bytes cellPayload;
            cellPayload.Append(MakeSubStr("EDID", edid));
            cellPayload.Append(MakeSubU8("DATA", 0));
            Bytes xclc;
            xclc.I32(gx);
            xclc.I32(gy);
            xclc.U32(0);
            cellPayload.Append(MakeSub("XCLC", xclc));
            const Bytes cellRecord = MakeRecord("CELL", cellFormId, 0, cellPayload);
            const Bytes landPayload = CompressEsmPayload(BuildTes4LandPayload(10.0f));
            const Bytes landRecord =
                MakeRecord("LAND", 0x4000u + static_cast<uint32_t>(idx), 0x00040000u, landPayload);
            const Bytes group9 = MakeGrup(LabelId(cellFormId), 9, landRecord);
            const Bytes group6 = MakeGrup(LabelId(cellFormId), 6, group9);
            subblockChildren.Append(cellRecord);
            subblockChildren.Append(group6);
        }
    }
    const Bytes extSubblock = MakeGrup(LabelXY(0, 0), 5, subblockChildren);
    const Bytes extBlock = MakeGrup(LabelXY(0, 0), 4, extSubblock);
    Bytes worldChildren;
    worldChildren.Append(MakeRecord("WRLD", kWorldspaceFormId, 0, wrldPayload));
    worldChildren.Append(MakeGrup(LabelId(kWorldspaceFormId), 1, extBlock));
    out.Append(MakeGrup(LabelTag("WRLD"), 0, worldChildren));
    return out;
}

bool InActiveWindow(int32_t gx, int32_t gy, int32_t cx, int32_t cy)
{
    return std::abs(gx - cx) <= 1 && std::abs(gy - cy) <= 1;
}

bool HasHighResTerrain(const GameWorld &world, int32_t gx, int32_t gy)
{
    for (const GameInstance &inst : world.cell.instances) {
        if (inst.isTerrain && inst.cellExterior && inst.cellGridX == gx && inst.cellGridY == gy)
            return true;
    }
    return false;
}

bool AllLodTilesWellFormed(const GameWorld &world, int32_t centerX, int32_t centerY, int radius)
{
    bool ok = true;
    for (const LodTerrainTile &tile : world.lodTerrainTiles) {
        const int dx = std::abs(tile.gridX - centerX);
        const int dy = std::abs(tile.gridY - centerY);
        ok = ok && std::max(dx, dy) <= radius && !(dx <= 1 && dy <= 1);
        ok = ok && tile.mesh.vertices.size() == 81u;
        ok = ok && tile.mesh.indices.size() == 128u * 3u;
        ok = ok && tile.mesh.triangleCount == 128u;
        ok = ok && !tile.mesh.hasCollision;
        ok = ok && tile.mesh.shapes.size() == 1u;
        ok = ok && !tile.mesh.shapes[0].diffuseTexture.empty();
        for (const NifVertex &v : tile.mesh.vertices)
            ok = ok && std::isfinite(v.px) && std::isfinite(v.py) && std::isfinite(v.pz);
    }
    return ok;
}

void TestSyntheticSevenBySeven(const std::filesystem::path &tempDir)
{
    const std::filesystem::path esmPath = tempDir / "m27_seven_by_seven.esm";
    CHECK(WriteBytes(esmPath, BuildSevenBySevenPlugin()));

    // Default radius 3: 7x7 ring around (0,0) = 49 cells - 9 active = 40 LOD tiles.
    {
        GameWorld world;
        std::string error;
        const bool loaded = LoadGameWorld(esmPath.u8string(), world, error, "TestCell_0_0");
        CHECK(loaded);
        if (!loaded) {
            std::fprintf(stderr, "M27 synthetic load error: %s\n", error.c_str());
            return;
        }
        CHECK(world.esm.format == EsmPlugin::Tes4Tes5);
        CHECK(world.cell.exterior);
        CHECK(world.cell.gridX == 0 && world.cell.gridY == 0);
        CHECK(world.streamedCells.size() == 9u);
        CHECK(world.terrainCells == 9u);
        CHECK(world.staticBodies == 9u);
        CHECK(world.dynamicBodies == 0u);
        CHECK(world.lodRadius == 3);
        CHECK(world.lodTerrainTileCount == 40u);
        CHECK(world.LodTerrainCount() == 40u);
        CHECK(world.lodTerrainTiles.size() == 40u);
        CHECK(world.models.size() == 9u); // LOD tiles are kept outside the model/instance list
        CHECK(AllLodTilesWellFormed(world, 0, 0, 3));

        for (const LodTerrainTile &tile : world.lodTerrainTiles)
            CHECK(!InActiveWindow(tile.gridX, tile.gridY, 0, 0));
        for (int32_t gy = -1; gy <= 1; ++gy)
            for (int32_t gx = -1; gx <= 1; ++gx)
                CHECK(world.FindLodTerrainTile(gx, gy) == nullptr && HasHighResTerrain(world, gx, gy));
        CHECK(!HasHighResTerrain(world, 2, 0));
        CHECK(!HasHighResTerrain(world, 2, -1));
        CHECK(world.FindLodTerrainTile(2, 0) != nullptr);
        CHECK(world.FindLodTerrainTile(2, -1) != nullptr);
        CHECK(world.FindLodTerrainTile(3, 0) != nullptr);
        CHECK(world.FindLodTerrainTile(-3, 0) != nullptr);

        // Tile (2,0): 9x9 sampled from 33x33 LAND (step 4), VCLR tint, -0.25m Y offset.
        const LodTerrainTile *tile20 = world.FindLodTerrainTile(2, 0);
        CHECK(tile20 != nullptr);
        if (tile20 != nullptr) {
            const NifVertex &v0 = tile20->mesh.vertices[0];
            CHECK_NEAR(v0.px, 2.0f * 40.96f, 1e-3f);
            CHECK_NEAR(v0.py, 0.8f - 0.25f, 1e-3f);
            CHECK_NEAR(v0.pz, 0.0f, 1e-3f);
            CHECK_NEAR(v0.r, 64.0f / 255.0f, 1e-3f);
            CHECK_NEAR(v0.g, 128.0f / 255.0f, 1e-3f);
            CHECK_NEAR(v0.b, 32.0f / 255.0f, 1e-3f);
            const NifVertex &v88 = tile20->mesh.vertices[8u + 8u * 9u];
            // height = (10 + 32 + 32) * 8 gu = 592 gu = 5.92 m; -0.25 m offset.
            CHECK_NEAR(v88.px, (2.0f + 1.0f) * 40.96f, 1e-3f);
            CHECK_NEAR(v88.py, 5.92f - 0.25f, 1e-3f);
            CHECK_NEAR(v88.pz, -40.96f, 1e-3f);
            CHECK(v88.ny > 0.9f);
        }
        CHECK(world.models.size() == 9u);
        CHECK(world.physics.LiveBodyCount() == 9u); // terrain bodies only; zero for all 40 LOD tiles

        // Shift from (0,0) to (1,0): high-res still 9; prune x=-3 column, load new LOD.
        bool changed = false;
        error.clear();
        CHECK(StreamExteriorWindow(world, 1, 0, changed, error));
        CHECK(changed);
        CHECK(error.empty());
        CHECK(world.cell.gridX == 1 && world.cell.gridY == 0);
        CHECK(world.streamedCells.size() == 9u);
        CHECK(world.terrainCells == 9u);
        CHECK(world.staticBodies == 9u);
        CHECK(world.physics.LiveBodyCount() == 9u);
        CHECK(world.lodTerrainTileCount == 33u); // ring x[-2..3] y[-3..3] (42) - active 9 = 33
        CHECK(world.LodTerrainCount() == 33u);
        CHECK(AllLodTilesWellFormed(world, 1, 0, 3));
        CHECK(world.FindLodTerrainTile(-3, 0) == nullptr);
        CHECK(world.FindLodTerrainTile(-3, 3) == nullptr);
        CHECK(world.FindLodTerrainTile(-1, 0) != nullptr); // old high-res cell now distant LOD
        CHECK(world.FindLodTerrainTile(2, 0) == nullptr);   // old LOD cell now active high-res
        CHECK(world.FindLodTerrainTile(3, 0) != nullptr);
        CHECK(HasHighResTerrain(world, 2, 0));
        CHECK(HasHighResTerrain(world, 2, 1));
        CHECK(!HasHighResTerrain(world, -1, 0));
        for (const LodTerrainTile &tile : world.lodTerrainTiles)
            CHECK(!InActiveWindow(tile.gridX, tile.gridY, 1, 0));
        CHECK(world.models.size() <= 9u + 1u); // active terrain models <= 9 (9 terrain models)

        std::printf("M27 synthetic 7x7 radius=3: highres=9 lod=40->33 bodies=9 leaked=%zu\n",
                    PhysicsWorld::LeakedBodyCount());
    }
    CHECK(PhysicsWorld::LeakedBodyCount() == 0u);

    // Configurable radius 2: 5x5 ring minus 9 active = 16 tiles; shift prunes (-2,*) and loads (3,0).
    {
        GameWorldLoadOptions opts;
        opts.lodRadius = 2;
        GameWorld world;
        std::string error;
        const bool loaded = LoadGameWorld(esmPath.u8string(), world, error, "TestCell_0_0",
                                          std::numeric_limits<int32_t>::min(),
                                          std::numeric_limits<int32_t>::min(), nullptr, &opts);
        CHECK(loaded);
        if (!loaded) {
            std::fprintf(stderr, "M27 radius=2 load error: %s\n", error.c_str());
            return;
        }
        CHECK(world.lodRadius == 2);
        CHECK(world.lodTerrainTileCount == 16u);
        CHECK(world.LodTerrainCount() == 16u);
        CHECK(world.staticBodies == 9u);
        CHECK(world.physics.LiveBodyCount() == 9u);
        CHECK(AllLodTilesWellFormed(world, 0, 0, 2));
        CHECK(world.FindLodTerrainTile(2, 0) != nullptr);
        CHECK(world.FindLodTerrainTile(2, 2) != nullptr);
        CHECK(world.FindLodTerrainTile(3, 0) == nullptr);
        CHECK(world.FindLodTerrainTile(-2, 0) != nullptr);

        bool changed = false;
        error.clear();
        CHECK(StreamExteriorWindow(world, 1, 0, changed, error));
        CHECK(changed);
        CHECK(world.streamedCells.size() == 9u);
        CHECK(world.terrainCells == 9u);
        CHECK(world.staticBodies == 9u);
        CHECK(world.physics.LiveBodyCount() == 9u);
        CHECK(world.lodTerrainTileCount == 16u);
        CHECK(AllLodTilesWellFormed(world, 1, 0, 2));
        CHECK(world.FindLodTerrainTile(-2, 0) == nullptr);
        CHECK(world.FindLodTerrainTile(-2, 2) == nullptr);
        CHECK(world.FindLodTerrainTile(3, 0) != nullptr);
        CHECK(world.FindLodTerrainTile(3, -2) != nullptr);
        CHECK(world.FindLodTerrainTile(-1, 0) != nullptr);
        CHECK(world.FindLodTerrainTile(2, 0) == nullptr);
        CHECK(HasHighResTerrain(world, 2, 0));
        CHECK(world.lodTerrainTiles.size() == world.lodTerrainTileCount);

        std::printf("M27 synthetic 7x7 radius=2: highres=9 lod=16->16 bodies=9 leaked=%zu\n",
                    PhysicsWorld::LeakedBodyCount());
    }
    CHECK(PhysicsWorld::LeakedBodyCount() == 0u);
}

std::filesystem::path FindSkyrimEsm()
{
    std::error_code ec;
    const std::string env = EnvString("OPENCK_TEST_SKYRIM_ESM");
    if (!env.empty()) {
        const std::filesystem::path p = std::filesystem::u8path(env);
        if (std::filesystem::is_regular_file(p, ec))
            return p;
    }
    std::vector<std::filesystem::path> roots;
    const std::string drive = EnvString("SystemDrive");
    if (!drive.empty()) {
        roots.push_back(std::filesystem::u8path(drive + "\\XboxGames"));
        roots.push_back(std::filesystem::u8path(drive + "\\Program Files (x86)\\Steam\\steamapps\\common"));
    }
    roots.push_back(std::filesystem::u8path("C:\\XboxGames"));
    roots.push_back(std::filesystem::u8path("C:\\Program Files (x86)\\Steam\\steamapps\\common"));
    for (const std::filesystem::path &root : roots) {
        if (!std::filesystem::is_directory(root, ec))
            continue;
        for (std::filesystem::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_directory(ec))
                continue;
            const std::filesystem::path candidates[] = {
                it->path() / "Content" / "Data" / "Skyrim.esm",
                it->path() / "Data" / "Skyrim.esm",
            };
            for (const std::filesystem::path &candidate : candidates) {
                if (std::filesystem::is_regular_file(candidate, ec))
                    return candidate;
            }
        }
    }
    return {};
}

std::filesystem::path FindMorrowindEsm()
{
    std::error_code ec;
    const std::string env = EnvString("OPENCK_TEST_MORROWIND_ESM");
    if (!env.empty()) {
        const std::filesystem::path p = std::filesystem::u8path(env);
        if (std::filesystem::is_regular_file(p, ec))
            return p;
    }
    for (const OwnershipInstall &inst : OwnershipGuard::ScanLicensedInstalls()) {
        if (inst.game != "Morrowind")
            continue;
        const std::filesystem::path p = std::filesystem::u8path(inst.dataPath) / "Morrowind.esm";
        if (std::filesystem::is_regular_file(p, ec))
            return p;
    }
    const std::filesystem::path fallback =
        std::filesystem::u8path("C:\\XboxGames\\The Elder Scrolls III- Morrowind (PC)\\Content\\"
                                "Morrowind GOTY English\\Data Files\\Morrowind.esm");
    if (std::filesystem::is_regular_file(fallback, ec))
        return fallback;
    return {};
}

size_t LodMeshBytes(const GameWorld &world)
{
    size_t bytes = 0;
    for (const LodTerrainTile &tile : world.lodTerrainTiles) {
        bytes += tile.mesh.vertices.size() * sizeof(NifVertex);
        bytes += tile.mesh.indices.size() * sizeof(uint32_t);
    }
    return bytes;
}

void TestLiveSkyrimRiverwood()
{
    const std::filesystem::path esmPath = FindSkyrimEsm();
    if (esmPath.empty()) {
        std::printf("Skyrim M27 Riverwood LOD smoke: skipped (no local Skyrim.esm found)\n");
        return;
    }
    const double beforeMb = WorkingSetMb();
    {
        GameWorld world;
        std::string error;
        const bool loaded = LoadGameWorld(esmPath.u8string(), world, error, "Riverwood");
        CHECK(loaded);
        if (!loaded) {
            std::fprintf(stderr, "Skyrim M27 Riverwood load error: %s\n", error.c_str());
            return;
        }
        CHECK(world.esm.format == EsmPlugin::Tes4Tes5);
        CHECK(world.cell.exterior);
        CHECK(world.cell.editorId == "Riverwood");
        CHECK(world.cell.gridX == 4 && world.cell.gridY == -12);
        CHECK(world.streamedCells.size() == 9u);
        CHECK(world.terrainCells == 9u);
        CHECK(world.esm.inlineLands.empty()); // LAND stays lazy file-backed
        CHECK(world.LodTerrainCount() > 0u);
        CHECK(world.lodTerrainTileCount == world.lodTerrainTiles.size());
        CHECK(world.lodTerrainTileCount <= 40u);
        const int32_t cx = world.cell.gridX, cy = world.cell.gridY;
        bool allWellFormed = true;
        for (const LodTerrainTile &tile : world.lodTerrainTiles) {
            allWellFormed = allWellFormed && !InActiveWindow(tile.gridX, tile.gridY, cx, cy);
            allWellFormed = allWellFormed && tile.mesh.vertices.size() == 81u;
            allWellFormed = allWellFormed && tile.mesh.indices.size() == 128u * 3u;
            allWellFormed = allWellFormed && !tile.mesh.hasCollision;
        }
        CHECK(allWellFormed);
        CHECK(world.terrainCells == 9u);
        const size_t lodBytes = LodMeshBytes(world);
        CHECK(lodBytes > 0u && lodBytes <= 256u * 1024u);
        const double afterMb = WorkingSetMb();
        const double deltaMb = std::max(0.0, afterMb - beforeMb);
        CHECK(deltaMb < 2048.0);
        std::printf("Skyrim M27 Riverwood LOD smoke: cell='%s' grid=(%d,%d) highres=9 lod=%zu "
                    "lod_mesh_kb=%.1f working_set_mb=%.1f delta_mb=%.1f fatal_errors=0\n",
                    world.cell.editorId.c_str(), cx, cy, world.LodTerrainCount(),
                    double(lodBytes) / 1024.0, afterMb, deltaMb);
    }
    CHECK(PhysicsWorld::LeakedBodyCount() == 0u);
}

void TestLiveMorrowindSeydaNeen()
{
    const std::filesystem::path esmPath = FindMorrowindEsm();
    if (esmPath.empty()) {
        std::printf("Morrowind M27 Seyda Neen LOD smoke: skipped (no local Morrowind.esm found)\n");
        return;
    }
    const double beforeMb = WorkingSetMb();
    {
        GameWorld world;
        std::string error;
        const bool loaded = LoadGameWorld(esmPath.u8string(), world, error, "Seyda Neen");
        CHECK(loaded);
        if (!loaded) {
            std::fprintf(stderr, "Morrowind M27 Seyda Neen load error: %s\n", error.c_str());
            return;
        }
        CHECK(world.esm.format == EsmPlugin::Tes3);
        CHECK(world.cell.exterior);
        CHECK(world.cell.editorId == "Seyda Neen");
        CHECK(world.cell.gridX == -2 && world.cell.gridY == -9);
        CHECK(world.streamedCells.size() == 9u);
        CHECK(world.terrainCells == 9u);
        CHECK(world.LodTerrainCount() > 0u);
        CHECK(world.lodTerrainTileCount == world.lodTerrainTiles.size());
        CHECK(world.lodTerrainTileCount <= 40u);
        const int32_t cx = world.cell.gridX, cy = world.cell.gridY;
        bool allWellFormed = true;
        for (const LodTerrainTile &tile : world.lodTerrainTiles) {
            allWellFormed = allWellFormed && !InActiveWindow(tile.gridX, tile.gridY, cx, cy);
            allWellFormed = allWellFormed && tile.mesh.vertices.size() == 81u;
            allWellFormed = allWellFormed && tile.mesh.indices.size() == 128u * 3u;
            allWellFormed = allWellFormed && !tile.mesh.hasCollision;
        }
        CHECK(allWellFormed);
        const size_t lodBytes = LodMeshBytes(world);
        CHECK(lodBytes > 0u && lodBytes <= 256u * 1024u);
        const double afterMb = WorkingSetMb();
        const double deltaMb = std::max(0.0, afterMb - beforeMb);
        CHECK(deltaMb < 2048.0);
        std::printf("Morrowind M27 Seyda Neen LOD smoke: cell='%s' grid=(%d,%d) highres=9 lod=%zu "
                    "lod_mesh_kb=%.1f working_set_mb=%.1f delta_mb=%.1f fatal_errors=0\n",
                    world.cell.editorId.c_str(), cx, cy, world.LodTerrainCount(),
                    double(lodBytes) / 1024.0, afterMb, deltaMb);
    }
    CHECK(PhysicsWorld::LeakedBodyCount() == 0u);
}

} // namespace

int main()
{
    const std::filesystem::path tempDir = std::filesystem::temp_directory_path() / "openck_m27_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PhysicsWorld::InitializeJolt();
    TestSyntheticSevenBySeven(tempDir);
    TestLiveSkyrimRiverwood();
    TestLiveMorrowindSeydaNeen();
    CHECK(PhysicsWorld::LeakedBodyCount() == 0u);
    PhysicsWorld::ShutdownJolt();

    std::filesystem::remove_all(tempDir, ec);
    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
