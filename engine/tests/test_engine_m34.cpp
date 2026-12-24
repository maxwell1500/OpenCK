// Standalone M34 engine test: synthetic M25/M26-style TES5 world (continuous
// hills, flattened painted-road corridor, scattered props, bi-directionally
// XTEL-linked doors), walking across a cell border/road, door round trip, live
// LOD/view-distance/fog settings and missing --cell rejection.
#include "PhysicsWorld.hpp"
#include "game/GameSession.hpp"
#include "io/EsmReader.hpp"
#include "render/GameWorld.hpp"
#include "render/GlRenderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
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

Bytes MakeStatPayload(const char *editorId, const char *fullName, const char *modelPath)
{
    Bytes payload;
    payload.Append(MakeSubStr("EDID", editorId));
    payload.Append(MakeSubStr("FULL", fullName));
    payload.Append(MakeSubStr("MODL", modelPath));
    return payload;
}

Bytes MakeDoorPayload(const char *editorId, const char *fullName, const char *modelPath)
{
    Bytes payload;
    payload.Append(MakeSubStr("EDID", editorId));
    payload.Append(MakeSubStr("FULL", fullName));
    payload.Append(MakeSubStr("MODL", modelPath));
    return payload;
}

Bytes MakeRefPayload(const char *editorId, uint32_t baseFormId, float x, float y, float z, float rx = 0.0f,
                     float ry = 0.0f, float rz = 0.0f)
{
    Bytes payload;
    payload.Append(MakeSubStr("EDID", editorId));
    payload.Append(MakeSubU32("NAME", baseFormId));
    Bytes data;
    data.F32(x);
    data.F32(y);
    data.F32(z);
    data.F32(rx);
    data.F32(ry);
    data.F32(rz);
    payload.Append(MakeSub("DATA", data));
    return payload;
}

Bytes AppendXtel(const Bytes &payload, uint32_t targetDoorFormId, float x, float y, float z, float rz)
{
    Bytes xtel;
    xtel.U32(targetDoorFormId);
    xtel.F32(x);
    xtel.F32(y);
    xtel.F32(z);
    xtel.F32(0.0f);
    xtel.F32(0.0f);
    xtel.F32(rz);
    xtel.U32(0);
    Bytes out = payload;
    out.Append(MakeSub("XTEL", xtel));
    return out;
}

Bytes MakeCellRecord(uint32_t formId, const char *editorId, const char *fullName, bool interior,
                     int32_t gridX = 0, int32_t gridY = 0)
{
    Bytes payload;
    payload.Append(MakeSubStr("EDID", editorId));
    payload.Append(MakeSubStr("FULL", fullName));
    payload.Append(MakeSubU8("DATA", interior ? 1 : 0));
    if (!interior) {
        Bytes xclc;
        xclc.I32(gridX);
        xclc.I32(gridY);
        xclc.U32(0);
        payload.Append(MakeSub("XCLC", xclc));
    }
    return MakeRecord("CELL", formId, 0, payload);
}

Bytes MakeInteriorCellGroup(uint32_t cellFormId, const Bytes &cellRecord, const Bytes &refRecords)
{
    Bytes cellChildren = MakeGrup(LabelId(cellFormId), 9, refRecords);
    Bytes subblock;
    subblock.Append(cellRecord);
    subblock.Append(MakeGrup(LabelId(cellFormId), 6, cellChildren));
    Bytes interiorSubblock = MakeGrup(LabelId(0), 3, subblock);
    Bytes interiorBlock = MakeGrup(LabelId(0), 2, interiorSubblock);
    return MakeGrup(LabelTag("CELL"), 0, interiorBlock);
}

// Synthetic NetImmerse 4.0.0.2 quad accepted by NifReader (game units).
std::vector<uint8_t> BuildQuadNif4(float halfExtent)
{
    Bytes out;
    out.Str("NetImmerse File Format, Version 4.0.0.2\n");
    out.U32(0x04000002u);
    out.U32(3);
    {
        Bytes data;
        data.U16(4);
        data.I32(1);
        const float verts[12] = {-halfExtent, -halfExtent, 0, halfExtent, -halfExtent, 0, halfExtent, halfExtent, 0,
                                 -halfExtent, halfExtent, 0};
        for (float v : verts)
            data.F32(v);
        data.I32(1);
        const float normals[12] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
        for (float v : normals)
            data.F32(v);
        data.F32(0); data.F32(0); data.F32(0); data.F32(10.0f);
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
        const std::string type = "NiTriShapeData";
        out.U32(static_cast<uint32_t>(type.size()));
        out.Str(type);
        out.Append(data);
    }
    {
        Bytes node;
        const std::string name = "TestRoot";
        node.U32(static_cast<uint32_t>(name.size()));
        node.Str(name);
        node.I32(-1); node.I32(-1);
        node.U16(0);
        node.F32(0); node.F32(0); node.F32(0);
        const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        for (float v : identity)
            node.F32(v);
        node.F32(1.0f);
        node.F32(0); node.F32(0); node.F32(0);
        node.U32(0);
        node.I32(0);
        node.U32(1);
        node.I32(2);
        node.U32(0);
        const std::string type = "NiNode";
        out.U32(static_cast<uint32_t>(type.size()));
        out.Str(type);
        out.Append(node);
    }
    {
        Bytes shape;
        const std::string name = "TestShape";
        shape.U32(static_cast<uint32_t>(name.size()));
        shape.Str(name);
        shape.I32(-1); shape.I32(-1);
        shape.U16(0);
        shape.F32(0); shape.F32(0); shape.F32(0);
        const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        for (float v : identity)
            shape.F32(v);
        shape.F32(1.0f);
        shape.F32(0); shape.F32(0); shape.F32(0);
        shape.U32(0);
        shape.I32(0);
        shape.I32(0);
        shape.I32(-1);
        const std::string type = "NiTriShape";
        out.U32(static_cast<uint32_t>(type.size()));
        out.Str(type);
        out.Append(shape);
    }
    out.U32(1);
    out.I32(1);
    return out.b;
}

constexpr int kGrid = 33;
constexpr float kCellUnits = 4096.0f;
constexpr float kRoadY = 3000.0f;
constexpr uint32_t kLtexFormId = 0x200;
constexpr uint32_t kTxstFormId = 0x100;
constexpr uint32_t kWorldspaceFormId = 0x3c;
constexpr uint32_t kFloorBaseId = 0x5001;
constexpr uint32_t kRockBaseId = 0x5002;
constexpr uint32_t kDoorBaseId = 0x5003;
constexpr uint32_t kExtCellFormId = 0x1000u + 1u * 4u + 1u; // grid (1,1)
constexpr uint32_t kInteriorCellFormId = 0x2001;
constexpr uint32_t kExtDoorRefFormId = 0x6001;
constexpr uint32_t kIntDoorRefFormId = 0x6002;
constexpr uint32_t kFloorRefFormId = 0x6003;

float QuantHeight(int worldX, int worldY)
{
    const float wx = static_cast<float>(worldX);
    const float wy = static_cast<float>(worldY);
    const float base = 200.0f + 48.0f * std::sin(wx * 0.0011f) + 32.0f * std::cos(wy * 0.0009f) +
                       16.0f * std::sin((wx + wy) * 0.0017f);
    const float road = 160.0f + 0.002f * (wx - 8192.0f);
    const float dy = std::fabs(wy - kRoadY);
    float height = base;
    if (dy <= 512.0f) {
        height = road;
    } else if (dy <= 800.0f) {
        float t = (dy - 512.0f) / 288.0f;
        t = t * t * (3.0f - 2.0f * t);
        height = road * (1.0f - t) + base * t;
    }
    return std::round(height / 8.0f) * 8.0f;
}

float TerrainHeightMeters(float worldXGameUnits, float worldYGameUnits)
{
    return QuantHeight(static_cast<int>(std::lround(worldXGameUnits)),
                       static_cast<int>(std::lround(worldYGameUnits))) * 0.01f;
}

Bytes MakeVhgtBody(int gridX, int gridY)
{
    float heights[kGrid][kGrid] = {};
    for (int y = 0; y < kGrid; ++y)
        for (int x = 0; x < kGrid; ++x)
            heights[y][x] = QuantHeight(static_cast<int>(gridX * kCellUnits + x * 128.0f),
                                        static_cast<int>(gridY * kCellUnits + y * 128.0f));
    Bytes body;
    const float offsetUnits = heights[0][0] / 8.0f;
    body.F32(offsetUnits);
    float rowUnits = offsetUnits;
    for (int y = 0; y < kGrid; ++y) {
        const int dr = std::clamp(static_cast<int>(std::lround(heights[y][0] / 8.0f - rowUnits)), -128, 127);
        body.U8(static_cast<uint8_t>(static_cast<int8_t>(dr)));
        rowUnits += static_cast<float>(dr);
        float colUnits = rowUnits;
        for (int x = 1; x < kGrid; ++x) {
            const int dc = std::clamp(static_cast<int>(std::lround(heights[y][x] / 8.0f - colUnits)), -128, 127);
            body.U8(static_cast<uint8_t>(static_cast<int8_t>(dc)));
            colUnits += static_cast<float>(dc);
        }
    }
    body.Zeros(3);
    return body;
}

Bytes MakeLandPayload(int gridX, int gridY)
{
    Bytes payload;
    payload.Append(MakeSubU32("DATA", 4));
    Bytes vnml;
    for (int i = 0; i < kGrid * kGrid; ++i) {
        vnml.U8(0); vnml.U8(0); vnml.U8(127);
    }
    payload.Append(MakeSub("VNML", vnml));
    payload.Append(MakeSub("VHGT", MakeVhgtBody(gridX, gridY)));
    Bytes vclr;
    for (int i = 0; i < kGrid * kGrid; ++i) {
        vclr.U8(128); vclr.U8(128); vclr.U8(128);
    }
    payload.Append(MakeSub("VCLR", vclr));
    for (uint8_t q = 0; q < 4; ++q) {
        Bytes btxt;
        btxt.U32(kLtexFormId);
        btxt.U8(q); btxt.U8(0xff); btxt.U8(0xff); btxt.U8(0xff);
        payload.Append(MakeSub("BTXT", btxt));
    }
    Bytes atxt;
    atxt.U32(kLtexFormId);
    atxt.U8(0); atxt.U8(0x86); atxt.U8(1); atxt.U8(0);
    payload.Append(MakeSub("ATXT", atxt));
    Bytes vtxt;
    for (uint16_t pos : {uint16_t(0), uint16_t(17), uint16_t(288)}) {
        vtxt.U16(pos); vtxt.U16(0); vtxt.F32(pos == 17 ? 0.75f : 0.25f);
    }
    payload.Append(MakeSub("VTXT", vtxt));
    return payload;
}

Bytes BuildWorldPlugin()
{
    Bytes out;
    out.Append(MakeRecord("TES4", 0, 0, MakeTes4HeaderPayload()));

    Bytes ltex;
    ltex.Append(MakeSubStr("EDID", "M34_Ltex"));
    ltex.Append(MakeSubU32("TNAM", kTxstFormId));
    out.Append(MakeGrup(LabelTag("LTEX"), 0, MakeRecord("LTEX", kLtexFormId, 0, ltex)));

    Bytes txst;
    txst.Append(MakeSubStr("EDID", "M34_Txst"));
    txst.Append(MakeSubStr("TX00", "test\\ground.dds"));
    out.Append(MakeGrup(LabelTag("TXST"), 0, MakeRecord("TXST", kTxstFormId, 0, txst)));

    Bytes statGroup;
    statGroup.Append(MakeRecord("STAT", kFloorBaseId, 0,
                                MakeStatPayload("M34_FloorBase", "M34 Floor", "meshes/m34/floor.nif")));
    statGroup.Append(MakeRecord("STAT", kRockBaseId, 0,
                                MakeStatPayload("M34_RockBase", "M34 Rock", "meshes/m34/rock.nif")));
    out.Append(MakeGrup(LabelTag("STAT"), 0, statGroup));

    Bytes doorGroup;
    doorGroup.Append(MakeRecord("DOOR", kDoorBaseId, 0,
                                MakeDoorPayload("M34_DoorBase", "M34 Door", "meshes/m34/door.nif")));
    out.Append(MakeGrup(LabelTag("DOOR"), 0, doorGroup));

    Bytes wrld;
    wrld.Append(MakeSubStr("EDID", "Tamriel"));
    Bytes dnam;
    dnam.F32(-10000.0f); dnam.F32(-10000.0f);
    wrld.Append(MakeSub("DNAM", dnam));
    wrld.Append(MakeSubF32("NAM4", -10000.0f));

    Bytes subblockChildren;
    for (int gy = -1; gy <= 3; ++gy) {
        for (int gx = 0; gx < 4; ++gx) {
            const int idx = (gy + 1) * 4 + gx;
            const uint32_t cellFormId = 0x1000u + static_cast<uint32_t>(idx);
            const std::string edid = "M34_Cell_" + std::to_string(gx) + "_" + std::to_string(gy);
            Bytes cellRecord = MakeCellRecord(cellFormId, edid.c_str(), edid.c_str(), false, gx, gy);
            Bytes cellContent;
            cellContent.Append(MakeRecord("LAND", 0x4000u + static_cast<uint32_t>(idx), 0,
                                         MakeLandPayload(gx, gy)));
            if (gx == 1 && gy == 0) {
                const Bytes extDoor = AppendXtel(
                    MakeRefPayload("M34_ExtDoorRef", kDoorBaseId, 7500.0f, 3000.0f, 160.0f, 0.0f, 0.0f, 0.0f),
                    kIntDoorRefFormId, 0.0f, 0.0f, 16.0f, 0.0f);
                cellContent.Append(MakeRecord("REFR", kExtDoorRefFormId, 0, extDoor));
                const float rockPositions[3][2] = {{7100.0f, 3800.0f}, {7350.0f, 1200.0f}, {6600.0f, 1800.0f}};
                for (int r = 0; r < 3; ++r) {
                    const float rz = QuantHeight(static_cast<int>(rockPositions[r][0]),
                                                 static_cast<int>(rockPositions[r][1]));
                    const std::string refId = "M34_ScatterRock" + std::to_string(r + 1);
                    cellContent.Append(MakeRecord("REFR", 0x6010u + static_cast<uint32_t>(r), 0,
                                                  MakeRefPayload(refId.c_str(), kRockBaseId, rockPositions[r][0],
                                                                 rockPositions[r][1], rz)));
                }
            }
            const Bytes group9 = MakeGrup(LabelId(cellFormId), 9, cellContent);
            const Bytes group6 = MakeGrup(LabelId(cellFormId), 6, group9);
            subblockChildren.Append(cellRecord);
            subblockChildren.Append(group6);
        }
    }
    const Bytes extSubblock = MakeGrup(LabelXY(0, 0), 5, subblockChildren);
    const Bytes extBlock = MakeGrup(LabelXY(0, 0), 4, extSubblock);
    Bytes worldChildren;
    worldChildren.Append(MakeRecord("WRLD", kWorldspaceFormId, 0, wrld));
    worldChildren.Append(MakeGrup(LabelId(kWorldspaceFormId), 1, extBlock));
    out.Append(MakeGrup(LabelTag("WRLD"), 0, worldChildren));

    Bytes interiorRefs;
    const Bytes floorRef = MakeRefPayload("M34_InteriorFloorRef", kFloorBaseId, 0.0f, 0.0f, 0.0f);
    interiorRefs.Append(MakeRecord("REFR", kFloorRefFormId, 0, floorRef));
    const Bytes intDoor = AppendXtel(
        MakeRefPayload("M34_IntDoorRef", kDoorBaseId, 250.0f, 0.0f, 16.0f, 0.0f, 0.0f, 0.0f),
        kExtDoorRefFormId, 7200.0f, 3000.0f, 160.0f, 3.14159265f);
    interiorRefs.Append(MakeRecord("REFR", kIntDoorRefFormId, 0, intDoor));
    out.Append(MakeInteriorCellGroup(kInteriorCellFormId,
                                     MakeCellRecord(kInteriorCellFormId, "M34_Interior", "M34 Interior", true),
                                     interiorRefs));
    return out;
}

void AimAt(GameSession &session, Vec3 target)
{
    const Vec3 pos = session.PlayerPosition();
    const Vec3 eye{pos.x, pos.y + 1.5f, pos.z};
    const float dx = target.x - eye.x;
    const float dy = target.y - eye.y;
    const float dz = target.z - eye.z;
    const float horiz = std::sqrt(dx * dx + dz * dz);
    session.SetPlayerAim(std::atan2(dx, -dz), std::atan2(dy, std::max(horiz, 1.0e-4f)));
}

void TestLiveSettingsAndCellGuards(const std::filesystem::path &esmPath)
{
    {
        GameWorld world;
        std::string error;
        GameWorldLoadOptions options;
        options.lodRadius = 3;
        const bool loaded = LoadGameWorld(esmPath.u8string(), world, error, "M34_Cell_1_0", std::numeric_limits<int>::min(),
                                          std::numeric_limits<int>::min(), nullptr, &options);
        CHECK(loaded);
        if (loaded) {
            CHECK(world.cell.exterior);
            CHECK(world.cell.editorId == "M34_Cell_1_0");
            const size_t initialLod = world.LodTerrainCount();
            CHECK(initialLod > 0u);
            bool changed = false;
            CHECK(SetWorldLodRadius(world, 0, changed, error) && changed);
            CHECK(world.lodRadius == 0);
            CHECK(world.LodTerrainCount() == 0u);
            CHECK(SetWorldLodRadius(world, 4, changed, error) && changed);
            CHECK(world.lodRadius == 4);
            CHECK(world.LodTerrainCount() > 0u);
            CHECK(world.LodTerrainCount() != 0u);
            bool unchanged = true;
            CHECK(SetWorldLodRadius(world, 4, unchanged, error) && !unchanged);
        }
    }
    {
        // Explicit --cell miss must fail (no silent fallback to another cell).
        GameWorld world;
        std::string error;
        CHECK(!LoadGameWorld(esmPath.u8string(), world, error, "M34_NoSuchCell"));
        CHECK(error.find("not found") != std::string::npos);
    }
    {
        CHECK(ClampViewDistanceMeters(100.0f) == 100.0f);
        CHECK(ClampViewDistanceMeters(400.0f) == 400.0f);
        float start = 0.0f, end = 0.0f;
        ApplyViewDistanceFog(10.0f, 50.0f, 0.5f, 100.0f, start, end);
        const float fogStart05 = start, fogEnd05 = end;
        ApplyViewDistanceFog(10.0f, 50.0f, 1.5f, 400.0f, start, end);
        const float fogStart15 = start, fogEnd15 = end;
        CHECK(fogEnd15 > fogEnd05);
        CHECK(fogStart05 == 10.0f && fogStart15 == 10.0f);
        CHECK(fogEnd05 == 25.0f && fogEnd15 == 75.0f);
    }
}

void TestWalkAndDoors(const std::filesystem::path &esmPath)
{
    GameSession session;
    std::string error;
    GameWorldLoadOptions options;
    options.lodRadius = 3;
    CHECK(session.Initialize(esmPath.u8string(), &error, "M34_Cell_1_0", &options));
    if (!session.IsInitialized()) {
        std::fprintf(stderr, "M34 session init failed: %s\n", error.c_str());
        return;
    }
    CHECK(session.World().modelErrors.empty());
    CHECK(session.World().assembledNpcs == 0u);
    CHECK(session.World().streamedCells.size() >= 9u);

    auto placeOnTerrain = [&](float worldX, float worldY) {
        const float h = TerrainHeightMeters(worldX, worldY) + 0.08f;
        session.SetPlayerPosition({worldX * 0.01f, h, -worldY * 0.01f});
    };
    auto settle = [&](int frames) {
        openck::CharacterInput idle;
        for (int i = 0; i < frames; ++i) {
            session.World().physics.SetCharacterInput(session.World().player, idle);
            session.World().physics.StepFixed();
            session.Update(PhysicsWorld::FixedDeltaSeconds);
        }
    };

    // 1) Walk +X across the cell border x=8192cm (cell 1,1 -> 2,1) along the flattened road.
    placeOnTerrain(7000.0f, kRoadY);
    settle(20);
    float maxStepDy = 0.0f;
    float maxHeightError = 0.0f;
    float minY = 1.0e9f, maxY = -1.0e9f;
    bool groundedEveryFrame = true;
    bool finiteEveryFrame = true;
    float prevY = session.World().physics.GetCharacterState(session.World().player).position.y;
    float lastX = 0.0f;
    for (int frame = 0; frame < 240; ++frame) {
        openck::CharacterInput input;
        input.velocity = {3.4f, 0.0f, 0.0f};
        session.World().physics.SetCharacterInput(session.World().player, input);
        session.World().physics.StepFixed();
        session.Update(PhysicsWorld::FixedDeltaSeconds);
        const CharacterState st = session.World().physics.GetCharacterState(session.World().player);
        if (!st.onGround)
            groundedEveryFrame = false;
        if (!std::isfinite(st.position.x) || !std::isfinite(st.position.y) || !std::isfinite(st.position.z))
            finiteEveryFrame = false;
        const float stepDy = std::fabs(st.position.y - prevY);
        if (frame >= 2)
            maxStepDy = std::max(maxStepDy, stepDy);
        prevY = st.position.y;
        lastX = st.position.x;
        minY = std::min(minY, st.position.y);
        maxY = std::max(maxY, st.position.y);
        const float expected = QuantHeight(static_cast<int>(std::lround(st.position.x * 100.0f)),
                                           static_cast<int>(kRoadY)) * 0.01f;
        if (frame >= 2)
            maxHeightError = std::max(maxHeightError, std::fabs(st.position.y - expected));
    }
    CHECK(groundedEveryFrame);
    CHECK(finiteEveryFrame);
    CHECK(lastX > 82.5f); // crossed border x=81.92m
    CHECK(maxStepDy < 0.15f);
    CHECK(maxHeightError < 0.35f);
    CHECK(minY > 1.2f && maxY < 2.2f);
    const float borderMaxStep = maxStepDy;
    const float borderMaxErr = maxHeightError;
    const float borderEndX = lastX;

    // 2) Walk +Z (decreasing world Y) across the painted road corridor at x=5500cm.
    placeOnTerrain(5500.0f, 4200.0f);
    settle(20);
    float roadMaxStepDy = 0.0f;
    float roadPrevY = session.World().physics.GetCharacterState(session.World().player).position.y;
    bool roadGrounded = true;
    bool roadFinite = true;
    float roadLastZ = 0.0f;
    float roadMinY = 1.0e9f, roadMaxY = -1.0e9f;
    for (int frame = 0; frame < 300; ++frame) {
        openck::CharacterInput input;
        input.velocity = {0.0f, 0.0f, 3.4f};
        session.World().physics.SetCharacterInput(session.World().player, input);
        session.World().physics.StepFixed();
        session.Update(PhysicsWorld::FixedDeltaSeconds);
        const CharacterState st = session.World().physics.GetCharacterState(session.World().player);
        roadGrounded = roadGrounded && st.onGround;
        roadFinite = roadFinite && std::isfinite(st.position.x) && std::isfinite(st.position.y) &&
                     std::isfinite(st.position.z);
        if (frame >= 2)
            roadMaxStepDy = std::max(roadMaxStepDy, std::fabs(st.position.y - roadPrevY));
        roadPrevY = st.position.y;
        roadLastZ = st.position.z;
        roadMinY = std::min(roadMinY, st.position.y);
        roadMaxY = std::max(roadMaxY, st.position.y);
    }
    CHECK(roadGrounded);
    CHECK(roadFinite);
    CHECK(roadLastZ > -28.0f); // crossed road center at world Y=3000 (engine z=-30)
    CHECK(roadMaxStepDy < 0.15f);
    CHECK(roadMinY > 1.0f && roadMaxY < 3.5f);

    // 3) Linked door: aim at exterior door, E -> interior, aim at interior door, E -> exterior.
    placeOnTerrain(7240.0f, kRoadY);
    settle(20);
    bool doorRoundTrip = false;
    const GameInstance *extDoor = nullptr;
    for (const GameInstance &inst : session.World().cell.instances) {
        if (inst.refEditorId == "M34_ExtDoorRef") {
            extDoor = &inst;
            break;
        }
    }
    CHECK(extDoor != nullptr);
    if (extDoor != nullptr) {
        AimAt(session, {extDoor->position.x, extDoor->position.y + 0.5f, extDoor->position.z});
        const bool doorUsed = session.Interact();
        if (!doorUsed) {
            const Vec3 pp = session.PlayerPosition();
            std::fprintf(stderr,
                         "M34 door debug: player=(%.2f,%.2f,%.2f) yaw=%.3f pitch=%.3f door=(%.2f,%.2f,%.2f) "
                         "cell=(%d,%d) inst=(%d,%d ext=%d) msg='%s'\n",
                         pp.x, pp.y, pp.z, session.PlayerYaw(), session.PlayerPitch(), extDoor->position.x,
                         extDoor->position.y, extDoor->position.z, session.World().cell.gridX,
                         session.World().cell.gridY, extDoor->cellGridX, extDoor->cellGridY,
                         extDoor->cellExterior ? 1 : 0, session.LastMessage().c_str());
        }
        CHECK(doorUsed);
        session.Update(0.4f);
        CHECK(session.CellEditorId() == "M34_Interior");
        settle(10);
        const CharacterState inState = session.World().physics.GetCharacterState(session.World().player);
        CHECK(inState.onGround);
        CHECK(std::fabs(inState.position.x) < 1.0f && std::fabs(inState.position.z) < 1.0f);
        const GameInstance *intDoor = nullptr;
        for (const GameInstance &inst : session.World().cell.instances) {
            if (inst.refEditorId == "M34_IntDoorRef") {
                intDoor = &inst;
                break;
            }
        }
        CHECK(intDoor != nullptr);
        if (intDoor != nullptr) {
            AimAt(session, {intDoor->position.x, intDoor->position.y + 0.5f, intDoor->position.z});
            CHECK(session.Interact());
            session.Update(0.4f);
            CHECK(session.CellEditorId() == "M34_Cell_1_0");
            settle(10);
            const CharacterState outState = session.World().physics.GetCharacterState(session.World().player);
            CHECK(outState.onGround);
            CHECK(std::fabs(outState.position.x - 72.0f) < 1.0f);
            CHECK(std::fabs(outState.position.z + 30.0f) < 1.0f);
            doorRoundTrip = (session.CellEditorId() == "M34_Cell_1_0");
        }
    }

    std::printf("M34 engine walk: border_x=%.2f grounded=%d max_step_dy=%.3f max_height_err=%.3f "
                "road_z=%.2f road_grounded=%d road_max_step_dy=%.3f door_roundtrip=%d lod_live=ok fog=ok\n",
                borderEndX, groundedEveryFrame ? 1 : 0, borderMaxStep, borderMaxErr, roadLastZ, roadGrounded ? 1 : 0,
                roadMaxStepDy, doorRoundTrip ? 1 : 0);
}

bool RunCommandCapture(const std::string &command, std::string &output, int &exitCode)
{
    output.clear();
    exitCode = -1;
#ifdef _WIN32
    static unsigned int sRunSerial = 0;
    const unsigned int serial = ++sRunSerial;
    std::error_code ec;
    const std::filesystem::path logPath =
        std::filesystem::temp_directory_path(ec) /
        ("openck_m34_proc_" + std::to_string(GetCurrentProcessId()) + "_" + std::to_string(serial) + ".log");
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE outHandle = CreateFileW(logPath.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (outHandle == INVALID_HANDLE_VALUE)
        return false;
    const int wideLen = MultiByteToWideChar(CP_UTF8, 0, command.c_str(), -1, nullptr, 0);
    std::wstring wideCommand(static_cast<size_t>(std::max(1, wideLen)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, command.c_str(), -1, wideCommand.data(), wideLen);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = outHandle;
    si.hStdError = outHandle;
    PROCESS_INFORMATION pi{};
    const BOOL created = CreateProcessW(nullptr, wideCommand.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                        nullptr, &si, &pi);
    CloseHandle(outHandle);
    if (!created) {
        std::filesystem::remove(logPath, ec);
        return false;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    exitCode = static_cast<int>(code);
    std::ifstream in(logPath, std::ios::binary);
    if (in)
        output.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::filesystem::remove(logPath, ec);
    return true;
#else
    (void)command;
    return false;
#endif
}

std::string FindSkyrimEsm()
{
    std::error_code ec;
    const char *env = std::getenv("OPENCK_TEST_SKYRIM_ESM");
    if (env != nullptr && *env != '\0') {
        const std::filesystem::path path = std::filesystem::u8path(env);
        if (std::filesystem::is_regular_file(path, ec))
            return path.u8string();
    }
    const std::filesystem::path fixed = std::filesystem::u8path(
        "C:\\XboxGames\\The Elder Scrolls V- Skyrim Special Edition (PC)\\Content\\Data\\Skyrim.esm");
    return std::filesystem::is_regular_file(fixed, ec) ? fixed.u8string() : std::string();
}

void TestCliLiveModes(const std::filesystem::path &pluginPath, const std::filesystem::path &engineExe)
{
    std::error_code ec;
    if (engineExe.empty() || !std::filesystem::is_regular_file(engineExe, ec)) {
        std::printf("M34 engine CLI modes: skipped (openck_engine.exe not found)\n");
        return;
    }
    {
        const std::string command = "\"" + engineExe.u8string() + "\" --game \"" + pluginPath.u8string() +
                                    "\" --cell M34_Cell_1_0 --lod-radius 3 --settings-smoke";
        std::string output;
        int exitCode = -1;
        const bool ran = RunCommandCapture(command, output, exitCode);
        CHECK(ran);
        CHECK(exitCode == 0);
        const size_t pos = output.find("settings-smoke:");
        CHECK(pos != std::string::npos);
        CHECK(output.find("result=PASS", pos) != std::string::npos);
        if (exitCode != 0 || pos == std::string::npos)
            std::fprintf(stderr, "M34 settings-smoke output:\n%s\n", output.c_str());
        if (pos != std::string::npos) {
            const size_t end = output.find('\n', pos);
            std::printf("M34 live %s\n", output.substr(pos, end == std::string::npos ? end : end - pos).c_str());
        }
    }
    const std::string skyrim = FindSkyrimEsm();
    if (skyrim.empty()) {
        std::printf("M34 6-hold Skyrim travel benchmark: skipped (Skyrim.esm not found)\n");
        return;
    }
    {
        const std::string command = "\"" + engineExe.u8string() + "\" --game \"" + skyrim +
                                    "\" --cell Riverwood --travel-benchmark "
                                    "\"Riverwood,Whiterun,SolitudeOrigin,WindhelmOrigin,RiftenOrigin,MarkarthOrigin\"";
        std::string output;
        int exitCode = -1;
        const bool ran = RunCommandCapture(command, output, exitCode);
        CHECK(ran);
        CHECK(exitCode == 0);
        const size_t pos = output.find("travel-benchmark summary:");
        CHECK(pos != std::string::npos);
        unsigned long long evictedTotal = 0;
        double peakMb = 0.0;
        int passSeen = 0;
        size_t cellsSeen = 0, transitionsSeen = 0;
        if (pos != std::string::npos) {
            const std::string line = output.substr(pos, output.find('\n', pos) - pos);
            std::sscanf(line.c_str(),
                        "travel-benchmark summary: cells=%zu transitions=%zu evicted_total=%llu "
                        "peak_working_set_mb=%lf",
                        &cellsSeen, &transitionsSeen, &evictedTotal, &peakMb);
            passSeen = line.find("result=PASS") != std::string::npos ? 1 : 0;
        }
        CHECK(cellsSeen == 6u);
        CHECK(transitionsSeen == 5u);
        CHECK(evictedTotal > 0u);
        CHECK(peakMb > 0.0);
        CHECK(passSeen == 1);
        if (pos == std::string::npos || exitCode != 0)
            std::fprintf(stderr, "M34 6-hold travel benchmark output:\n%s\n", output.c_str());
        if (pos != std::string::npos) {
            const size_t end = output.find('\n', pos);
            std::printf("M34 6-hold Skyrim %s\n", output.substr(pos, end == std::string::npos ? end : end - pos).c_str());
        }
    }
}

} // namespace

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::filesystem::path tempDir =
        std::filesystem::temp_directory_path() /
        ("openck_m34_engine_" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    const std::filesystem::path pluginPath = tempDir / "m34_world.esp";
    const Bytes plugin = BuildWorldPlugin();
    const bool wrotePlugin = WriteBytes(pluginPath, plugin.b);
    const bool wroteFloor = WriteBytes(tempDir / "meshes" / "m34" / "floor.nif", BuildQuadNif4(500.0f));
    const bool wroteRock = WriteBytes(tempDir / "meshes" / "m34" / "rock.nif", BuildQuadNif4(60.0f));
    const bool wroteDoor = WriteBytes(tempDir / "meshes" / "m34" / "door.nif", BuildQuadNif4(100.0f));
    CHECK(wrotePlugin && wroteFloor && wroteRock && wroteDoor);

    PhysicsWorld::InitializeJolt();
    TestLiveSettingsAndCellGuards(pluginPath);
    TestWalkAndDoors(pluginPath);
    const std::filesystem::path selfDir =
        argc > 0 ? std::filesystem::absolute(std::filesystem::u8path(argv[0])).parent_path()
                 : std::filesystem::current_path();
    TestCliLiveModes(pluginPath, selfDir / "openck_engine.exe");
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
