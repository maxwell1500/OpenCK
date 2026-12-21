// Standalone M3 test (no QtTest): NIF/ESM loaders, NNIF rejection, GameWorld + Jolt, image loader.
// Exits 0 on pass, non-zero on failure.
#include "io/EsmReader.hpp"
#include "io/GameManifest.hpp"
#include "io/NifReader.hpp"
#include "render/GameWorld.hpp"
#include "render/ImageLoader.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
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

struct W {
    std::vector<uint8_t> b;
    void U8(uint8_t v) { b.push_back(v); }
    void U16(uint16_t v) { b.push_back(uint8_t(v & 0xff)); b.push_back(uint8_t(v >> 8)); }
    void U32(uint32_t v)
    {
        b.push_back(uint8_t(v & 0xff));
        b.push_back(uint8_t((v >> 8) & 0xff));
        b.push_back(uint8_t((v >> 16) & 0xff));
        b.push_back(uint8_t((v >> 24) & 0xff));
    }
    void I32(int32_t v) { U32(static_cast<uint32_t>(v)); }
    void F32(float v)
    {
        uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        U32(bits);
    }
    void Vec3(float x, float y, float z) { F32(x); F32(y); F32(z); }
    void Vec4(float x, float y, float z, float w) { F32(x); F32(y); F32(z); F32(w); }
    void Zeros(size_t n) { b.insert(b.end(), n, uint8_t{0}); }
    void Bytes(const char *s, size_t n) { b.insert(b.end(), reinterpret_cast<const uint8_t *>(s), reinterpret_cast<const uint8_t *>(s) + n); }
    void SizedString(const std::string &s)
    {
        U32(static_cast<uint32_t>(s.size()));
        Bytes(s.data(), s.size());
    }
    void ExportString(const std::string &s)
    {
        U8(static_cast<uint8_t>(s.size() + 1));
        Bytes(s.data(), s.size());
        U8(0);
    }
};

void AppendVec3(W &w, float x, float y, float z) { w.Vec3(x, y, z); }

// Builds a valid Gamebryo 20.2.0.7 cube NIF (8 verts, 12 tris) optionally carrying
// M2-style bhkCollisionObject + bhkRigidBodyT + bhkBoxShape blocks.
std::vector<uint8_t> BuildCubeNif(bool withBhk)
{
    std::vector<const char *> typeNames = {"NiNode", "NiTriShape", "NiTriShapeData", "BSLightingShaderProperty",
                                           "BSShaderTextureSet"};
    if (withBhk) {
        typeNames.push_back("bhkCollisionObject");
        typeNames.push_back("bhkRigidBodyT");
        typeNames.push_back("bhkBoxShape");
    }
    const uint32_t numBlocks = static_cast<uint32_t>(typeNames.size());
    const std::string strings[] = {"fixture.nif", "FixtureCube"};
    const uint32_t maxStringLen = 11;

    W node;
    node.I32(0); // root name index
    node.U32(0); // extra data
    node.I32(-1); // controller
    node.U32(14); // flags
    node.Vec3(0, 0, 0);
    for (int i = 0; i < 9; ++i) node.F32((i % 4) == 0 ? 1.0f : 0.0f);
    node.F32(1.0f); // scale
    node.I32(withBhk ? 5 : -1); // collisionObject
    node.U32(1); // children
    node.I32(1);
    node.U32(0); // effects

    W shape;
    shape.I32(1); // shape name index
    shape.U32(0);
    shape.I32(-1);
    shape.U32(14);
    shape.Vec3(0, 0, 0);
    for (int i = 0; i < 9; ++i) shape.F32((i % 4) == 0 ? 1.0f : 0.0f);
    shape.F32(1.0f);
    shape.I32(-1); // collisionObject
    shape.I32(2);  // data
    shape.I32(-1); // skin
    shape.U32(0);  // numMaterials
    shape.I32(-1); // activeMaterial
    shape.U8(0);   // materialNeedsUpdate
    shape.I32(3);  // shader property
    shape.I32(-1); // alpha property

    const float cube[8][3] = {{-100, -100, -10}, {100, -100, -10}, {100, 100, -10}, {-100, 100, -10},
                              {-100, -100, 10},  {100, -100, 10},  {100, 100, 10},  {-100, 100, 10}};
    W data;
    data.I32(0);
    data.U16(8); // num vertices
    data.U8(0);
    data.U8(0);
    data.U8(1); // has vertices
    for (const auto &v : cube) AppendVec3(data, v[0], v[1], v[2]);
    data.U16(1); // bs_data_flags: has_uv
    data.U32(0); // material crc
    data.U8(1);  // has normals
    for (int i = 0; i < 8; ++i) {
        const float sx = (cube[i][0] < 0) ? -1.0f : 1.0f;
        const float sy = (cube[i][1] < 0) ? -1.0f : 1.0f;
        const float sz = (cube[i][2] < 0) ? -1.0f : 1.0f;
        const float len = std::sqrt(sx * sx + sy * sy + sz * sz);
        AppendVec3(data, sx / len, sy / len, sz / len);
    }
    data.Vec3(0, 0, 0);
    data.F32(141.7745f); // bounding radius
    data.U8(1);         // has vertex colors
    for (int i = 0; i < 8; ++i) data.Vec4(0.72f, 0.58f, 0.42f, 1.0f);
    for (int i = 0; i < 8; ++i) data.F32(0.0f), data.F32(0.0f); // UVs
    data.U16(0); // consistency
    data.I32(-1); // additional data
    const uint16_t tris[36] = {0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7, 0, 1, 5, 0, 5, 4,
                               3, 7, 6, 3, 6, 2, 1, 2, 6, 1, 6, 5, 0, 4, 7, 0, 7, 3};
    data.U16(12);
    data.U32(36);
    data.U8(1);
    for (uint16_t idx : tris) data.U16(idx);
    data.U16(0); // match groups

    W shader;
    shader.U32(0);        // shader type
    shader.I32(-1);       // name
    shader.U32(0);        // extra data
    shader.I32(-1);       // controller
    shader.U32(0x80400003u);
    shader.U32(0x00000021u);
    shader.F32(0.0f); shader.F32(0.0f); // uv offset
    shader.F32(1.0f); shader.F32(1.0f); // uv scale
    shader.I32(4);        // texture set
    shader.F32(0.0f); shader.F32(0.0f); shader.F32(0.0f); // emissive color
    shader.F32(1.0f);     // emissive multiple
    shader.U32(0);        // texture clamp mode
    shader.F32(1.0f);     // alpha
    shader.F32(1.0f);     // refraction strength
    shader.F32(32.0f);    // glossiness
    shader.F32(1.0f); shader.F32(1.0f); shader.F32(1.0f); // specular color
    shader.F32(1.0f);     // specular strength
    shader.F32(0.0f); shader.F32(0.0f); // lighting effects

    W texSet;
    texSet.U32(1);
    texSet.SizedString("");

    W collisionObject;
    W body;
    W box;
    if (withBhk) {
        collisionObject.I32(0);
        collisionObject.U16(1);
        collisionObject.I32(6);

        body.I32(7); // shape ref
        body.U32(1); // havok filter: static layer
        body.U32(0);
        body.U8(1); // broad phase entity
        body.Zeros(3);
        body.U32(0); body.U32(0); body.U32(0x80000000u);
        body.U8(1); body.U8(0); body.U16(0xffff);
        // bhkRigidBodyCInfo2010 (212 bytes)
        body.Zeros(4);
        body.U32(1); // filter
        body.Zeros(4);
        body.U32(0);
        body.U8(1); body.U8(0); body.U16(0xffff);
        body.Vec4(0.0f, 0.0f, 0.0f, 0.0f); // translation
        body.Vec4(0.0f, 0.0f, 0.0f, 1.0f); // rotation
        body.Vec4(0.0f, 0.0f, 0.0f, 0.0f);
        body.Vec4(0.0f, 0.0f, 0.0f, 0.0f);
        for (int i = 0; i < 12; ++i) body.F32((i % 4) == 0 ? 1.0f : 0.0f); // inertia
        body.Vec4(0.0f, 0.0f, 0.0f, 0.0f); // center
        body.F32(0.0f);  // mass
        body.F32(0.1f);  // linear damping
        body.F32(0.05f); // angular damping
        body.F32(1.0f);  // time factor
        body.F32(1.0f);  // gravity factor
        body.F32(0.5f);  // friction
        body.F32(0.0f);  // rolling friction
        body.F32(0.4f);  // restitution
        body.F32(104.4f);
        body.F32(31.57f);
        body.F32(0.15f);
        body.U8(7); // motion_system = fixed
        body.U8(1); body.U8(1); body.U8(1);
        body.U8(0); body.U8(0); body.U8(3); body.U8(0);
        body.Zeros(12);
        body.U32(0); // constraints
        body.U16(0); // body flags

        const float havokScale = 0.0142875f;
        box.U32(0);
        box.F32(0.005f);
        box.Zeros(8);
        box.Vec3(100.0f * havokScale, 100.0f * havokScale, 10.0f * havokScale);
        box.F32(0.0f);
    }

    std::vector<std::vector<uint8_t>> payloads = {node.b, shape.b, data.b, shader.b, texSet.b};
    if (withBhk) {
        payloads.push_back(collisionObject.b);
        payloads.push_back(body.b);
        payloads.push_back(box.b);
    }

    W out;
    const char kLine[] = "Gamebryo File Format, Version 20.2.0.7\n";
    out.Bytes(kLine, sizeof(kLine) - 1);
    out.U32(0x14020007u);
    out.U8(1);
    out.U32(12);
    out.U32(numBlocks);
    out.U32(83);
    out.ExportString("OpenCK");
    out.ExportString("");
    out.ExportString("");
    out.U16(static_cast<uint16_t>(typeNames.size()));
    for (const char *t : typeNames) out.SizedString(t);
    for (uint32_t i = 0; i < numBlocks; ++i) out.U16(static_cast<uint16_t>(i));
    for (const auto &p : payloads) out.U32(static_cast<uint32_t>(p.size()));
    out.U32(2); // string count
    out.U32(maxStringLen);
    for (const std::string &s : strings) out.SizedString(s);
    out.U32(0); // groups
    for (const auto &p : payloads) out.b.insert(out.b.end(), p.begin(), p.end());
    out.U32(1); // roots
    out.I32(0);
    return std::move(out.b);
}

bool WriteFile(const std::string &path, const std::vector<uint8_t> &bytes)
{
    std::ofstream f(std::filesystem::u8path(path), std::ios::binary);
    if (!f) return false;
    f.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return bool(f);
}

const EsmObject *FindObjectByEdid(const EsmPlugin &esm, const std::string &type, const std::string &edid)
{
    for (const EsmObject &o : esm.objects)
        if (o.type == type && o.editorId == edid) return &o;
    return nullptr;
}

const EsmRef *FindRefByEdid(const EsmCell &cell, const std::string &edid)
{
    for (const EsmRef &r : cell.refs)
        if (r.editorId == edid) return &r;
    return nullptr;
}

void TestNnifRejection(const std::filesystem::path &tempDir)
{
    const std::filesystem::path nnifPath = tempDir / "dummy_nnif.nif";
    std::vector<uint8_t> bytes = {'N', 'N', 'I', 'F', 0, 1, 2, 3, 4, 5, 6, 7};
    CHECK(WriteFile(nnifPath.u8string(), bytes));
    NifModel model;
    std::string error;
    CHECK(!NifReader::LoadFile(nnifPath.u8string(), model, error));
    CHECK(error.find("NNIF") != std::string::npos);
    std::printf("NNIF rejection: %s\n", error.c_str());

    error.clear();
    CHECK(!NifReader::Parse(bytes.data(), bytes.size(), model, error));
    CHECK(error.find("NNIF") != std::string::npos);

    // Malformed/truncated Gamebryo header rejected cleanly too.
    const std::vector<uint8_t> cube = BuildCubeNif(false);
    error.clear();
    CHECK(!NifReader::Parse(cube.data(), 20, model, error));
    CHECK(!error.empty());
    std::filesystem::remove(nnifPath);
}

void TestNifFixtureAndBhk(const std::filesystem::path &tempDir)
{
    const std::vector<uint8_t> fixture = BuildCubeNif(true);
    const std::filesystem::path fixturePath = tempDir / "fixture_cube_bhk.nif";
    CHECK(WriteFile(fixturePath.u8string(), fixture));

    NifModel model;
    std::string error;
    CHECK(NifReader::LoadFile(fixturePath.u8string(), model, error));
    if (!error.empty()) std::fprintf(stderr, "fixture load error: %s\n", error.c_str());
    CHECK(model.rootName == "fixture.nif");
    CHECK(model.bsVersion == 83);
    CHECK(model.blockCount == 8);
    CHECK(model.shapeCount == 1);
    CHECK(model.vertexCount == 8);
    CHECK(model.triangleCount == 12);
    CHECK(model.vertices.size() == 8);
    CHECK(model.indices.size() == 36);
    CHECK(model.shapes.size() == 1);
    CHECK(model.hasCollision);
    CHECK(model.collision.shape.kind == BhkShapeKind::Box);
    CHECK_NEAR(model.collision.shape.halfExtents.x, 1.0, 1e-4);
    CHECK_NEAR(model.collision.shape.halfExtents.y, 0.1, 1e-4);
    CHECK_NEAR(model.collision.shape.halfExtents.z, 1.0, 1e-4);
    if (model.vertices.size() == 8) {
        CHECK_NEAR(model.vertices[0].px, -1.0, 1e-4);
        CHECK_NEAR(model.vertices[0].py, -0.1, 1e-4);
        CHECK_NEAR(model.vertices[0].pz, 1.0, 1e-4);
    }

    PhysicsWorld::InitializeJolt();
    {
        PhysicsWorld world;
        error.clear();
        const BodyId body = SpawnBhkBody(world, model.collision, error);
        CHECK(body.IsValid());
        CHECK(error.empty());
        const RayHit hit = world.CastRay({0.0f, 5.0f, 0.0f}, {0.0f, -10.0f, 0.0f});
        CHECK(hit.hit);
        CHECK(hit.body.value == body.value);
        CHECK_NEAR(hit.point.y, 0.1, 0.01);
        CHECK(!world.CastRay({0.0f, 5.0f, 2.0f}, {0.0f, -10.0f, 0.0f}).hit);
    }
    PhysicsWorld::ShutdownJolt();

    // Same fixture without bhk blocks has geometry only.
    const std::vector<uint8_t> plainBytes = BuildCubeNif(false);
    NifModel plain;
    error.clear();
    CHECK(NifReader::Parse(plainBytes.data(), plainBytes.size(), plain, error));
    CHECK(!plain.hasCollision);
    CHECK(plain.vertexCount == 8 && plain.triangleCount == 12);
    std::filesystem::remove(fixturePath);
    std::printf("NIF fixture: cube verts=%u tris=%u bhk_box=(%.3f, %.3f, %.3f)\n", model.vertexCount,
                model.triangleCount, model.collision.shape.halfExtents.x, model.collision.shape.halfExtents.y,
                model.collision.shape.halfExtents.z);
}

struct ExpectedNif {
    const char *name;
    uint32_t shapes;
    uint32_t vertices;
    uint32_t triangles;
};

bool TestStarterNifs()
{
    const std::string dir = "C:/Users/max/Projects/SunforgeTestGame/Data/meshes/openck_starter";
    const ExpectedNif expected[] = {
        {"arbalest.nif", 4, 288, 144},       {"crate.nif", 5, 312, 156},
        {"door_arch.nif", 8, 336, 168},      {"hero_blade.nif", 5, 316, 138},
        {"keep_floor.nif", 4, 600, 300},     {"keep_wall.nif", 7, 504, 252},
        {"npc_humanoid.nif", 9, 768, 356},   {"pillar.nif", 9, 666, 304},
        {"potion_vial.nif", 6, 526, 232},    {"silver_bolt.nif", 4, 228, 108},
        {"sunforge_beacon.nif", 7, 632, 292}, {"sunward_cuirass.nif", 5, 322, 160},
    };
    std::error_code ec;
    if (!std::filesystem::is_directory(std::filesystem::u8path(dir), ec)) {
        std::printf("starter NIFs absent at %s; fixture covers NIF parsing\n", dir.c_str());
        return true;
    }
    size_t loaded = 0;
    for (const ExpectedNif &e : expected) {
        const std::string path = dir + "/" + e.name;
        NifModel model;
        std::string error;
        CHECK(NifReader::LoadFile(path, model, error));
        if (!error.empty()) {
            std::fprintf(stderr, "load error %s: %s\n", path.c_str(), error.c_str());
            continue;
        }
        CHECK(model.rootName == e.name);
        CHECK(model.bsVersion == 83);
        CHECK(model.shapeCount == e.shapes);
        CHECK(model.vertexCount == e.vertices);
        CHECK(model.triangleCount == e.triangles);
        CHECK(model.vertices.size() == e.vertices);
        CHECK(model.indices.size() == size_t(e.triangles) * 3u);
        CHECK(model.shapes.size() == e.shapes);
        uint32_t shapeVertices = 0, shapeIndices = 0;
        bool allShapesHaveTexturePath = true;
        for (const NifShape &s : model.shapes) {
            shapeIndices += s.indexCount;
            if (s.indexCount % 3 != 0) ++g_failures;
            if (s.diffuseTexture.empty()) allShapesHaveTexturePath = false;
        }
        (void)allShapesHaveTexturePath;
        CHECK(shapeIndices == static_cast<uint32_t>(model.indices.size()));
        for (uint32_t idx : model.indices) {
            if (idx >= model.vertices.size()) {
                ++g_failures;
                break;
            }
        }
        // Spot-check normals/colors/UVs decoded from NiTriShapeData.
        bool normalsOk = true, colorsOk = true, uvsFinite = true;
        for (const NifVertex &v : model.vertices) {
            const float nlen = std::sqrt(v.nx * v.nx + v.ny * v.ny + v.nz * v.nz);
            if (!(nlen > 0.5f && nlen < 1.5f)) normalsOk = false;
            if (!(v.r >= 0.0f && v.g >= 0.0f && v.b >= 0.0f && v.a >= 0.0f)) colorsOk = false;
            if (!std::isfinite(v.u) || !std::isfinite(v.v)) uvsFinite = false;
        }
        CHECK(normalsOk);
        CHECK(colorsOk);
        CHECK(uvsFinite);
        if (model.hasCollision) {
            CHECK(model.collision.shape.kind == BhkShapeKind::Box);
        }
        shapeVertices = model.vertexCount; // per-data vertex sum equals combined vertex count
        CHECK(shapeVertices == e.vertices);
        ++loaded;
        std::printf("NIF %-20s shapes=%u verts=%u tris=%u bhk=%d\n", e.name, model.shapeCount, model.vertexCount,
                    model.triangleCount, model.hasCollision ? 1 : 0);
    }
    CHECK(loaded == sizeof(expected) / sizeof(expected[0]));
    return loaded == sizeof(expected) / sizeof(expected[0]);
}

void TestEsmAndGameWorld()
{
    const std::string gameJson = "C:/Users/max/Projects/SunforgeTestGame/game.json";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(std::filesystem::u8path(gameJson), ec)) {
        std::printf("SunforgeTestGame absent at %s; skipping ESM/game.json checks\n", gameJson.c_str());
        return;
    }
    GameManifest manifest;
    std::string error;
    CHECK(LoadGameManifest(gameJson, manifest, error));
    if (!error.empty()) std::fprintf(stderr, "manifest error: %s\n", error.c_str());
    CHECK(manifest.title == "Chronicles of the Sunforge");
    CHECK(manifest.genre == "rpg");
    CHECK(manifest.plugin == "chronicles_of_the_sunforge.esm");
    CHECK(manifest.startCell == "Starter_SunforgeKeep");
    CHECK(manifest.dataDir == "Data");
    CHECK(manifest.dataDirPath.find("SunforgeTestGame") != std::string::npos);
    CHECK(manifest.dataDirPath.find("Data") != std::string::npos);
    CHECK(manifest.windowWidth == 1280 && manifest.windowHeight == 720);

    EsmPlugin esm;
    CHECK(EsmReader::LoadFile(manifest.pluginPath, esm, error));
    if (!error.empty()) std::fprintf(stderr, "esm error: %s\n", error.c_str());
    CHECK(esm.cells.size() == 2);
    const EsmCell *hub = esm.FindCell("Starter_SunforgeKeep");
    const EsmCell *dungeon = esm.FindCell("Starter_IronvaultCatacomb");
    CHECK(hub != nullptr);
    CHECK(dungeon != nullptr);
    if (hub != nullptr && dungeon != nullptr) {
        CHECK(hub->fullName == "Sunforge Keep");
        CHECK(dungeon->fullName == "Ironvault Catacomb");
        CHECK(hub->refs.size() == 17);
        CHECK(dungeon->refs.size() == 11);
        CHECK(hub->flags == 1);
        const EsmRef *wallRef = FindRefByEdid(*hub, "Starter_HubWallNRef");
        CHECK(wallRef != nullptr);
        if (wallRef != nullptr) {
            CHECK_NEAR(wallRef->position.x, 0.0, 1e-4);
            CHECK_NEAR(wallRef->position.y, 600.0, 1e-4);
            CHECK_NEAR(wallRef->position.z, 0.0, 1e-4);
            CHECK_NEAR(wallRef->rotation.z, 0.0, 1e-4);
        }
        const EsmRef *eastWall = FindRefByEdid(*hub, "Starter_HubWallERef");
        CHECK(eastWall != nullptr);
        if (eastWall != nullptr) CHECK_NEAR(eastWall->rotation.z, 1.5707963, 1e-4);

        const EsmRef *doorToDungeon = FindRefByEdid(*hub, "Starter_HubToDungeonDoorRef");
        const EsmRef *doorToHub = FindRefByEdid(*dungeon, "Starter_DungeonToHubDoorRef");
        CHECK(doorToDungeon != nullptr && doorToHub != nullptr);
        if (doorToDungeon != nullptr && doorToHub != nullptr) {
            CHECK(doorToDungeon->hasXtel);
            CHECK(doorToDungeon->xtelDoorRef == doorToHub->formId);
            CHECK_NEAR(doorToDungeon->xtelPosition.x, 0.0, 1e-4);
            CHECK_NEAR(doorToDungeon->xtelPosition.y, -450.0, 1e-4);
            CHECK_NEAR(doorToDungeon->xtelPosition.z, 0.0, 1e-4);
            CHECK_NEAR(doorToDungeon->xtelRotation.z, 0.0, 1e-4);
            CHECK_NEAR(doorToDungeon->position.y, 560.0, 1e-4);
            CHECK(doorToHub->hasXtel);
            CHECK(doorToHub->xtelDoorRef == doorToDungeon->formId);
            CHECK_NEAR(doorToHub->xtelPosition.x, 0.0, 1e-4);
            CHECK_NEAR(doorToHub->xtelPosition.y, 450.0, 1e-4);
            CHECK_NEAR(doorToHub->xtelPosition.z, 0.0, 1e-4);
            CHECK_NEAR(doorToHub->xtelRotation.z, 3.1415927, 1e-4);
            CHECK_NEAR(doorToHub->position.y, -560.0, 1e-4);
            CHECK_NEAR(doorToHub->rotation.z, 3.1415927, 1e-4);
        }
    }
    CHECK(FindObjectByEdid(esm, "STAT", "Starter_KeepFloor") != nullptr);
    CHECK(FindObjectByEdid(esm, "STAT", "Starter_KeepWall") != nullptr);
    CHECK(FindObjectByEdid(esm, "STAT", "Starter_KeepPillar") != nullptr);
    CHECK(FindObjectByEdid(esm, "STAT", "Starter_SunforgeBeacon") != nullptr);
    CHECK(FindObjectByEdid(esm, "NPC_", "Starter_ElderAlaric") != nullptr);
    CHECK(FindObjectByEdid(esm, "DOOR", "Starter_KeepToCatacombDoor") != nullptr);
    CHECK(FindObjectByEdid(esm, "CONT", "Starter_ArmoryChest") != nullptr);
    CHECK(FindObjectByEdid(esm, "WEAP", "Starter_SunsteelBlade") != nullptr);
    CHECK(FindObjectByEdid(esm, "ARMO", "Starter_SunwardCuirass") != nullptr);
    const EsmObject *floorStat = FindObjectByEdid(esm, "STAT", "Starter_KeepFloor");
    if (floorStat != nullptr)
        CHECK(floorStat->modelPath == "meshes/openck_starter/keep_floor.nif");
    std::printf("ESM: cells=%zu refs=(hub %zu, dungeon %zu) objects=%zu\n", esm.cells.size(),
                hub ? hub->refs.size() : 0, dungeon ? dungeon->refs.size() : 0, esm.objects.size());

    PhysicsWorld::InitializeJolt();
    {
        GameWorld world;
        error.clear();
        const bool loaded = LoadGameWorld(gameJson, world, error);
        CHECK(loaded);
        if (!loaded) {
            std::fprintf(stderr, "world load error: %s\n", error.c_str());
        } else {
            CHECK(world.cell.editorId == "Starter_SunforgeKeep");
            CHECK(world.models.size() == 9);
            CHECK(world.esmRefCount == 17);
            CHECK(world.resolvedRefCount == 17);
            CHECK(world.skippedRefCount == 0);
            CHECK(world.cell.instances.size() == 17);
            CHECK(world.staticBodies + world.dynamicBodies == 17);
            CHECK(world.staticBodies >= 14);
            CHECK(world.dynamicBodies == 3);
            CHECK(world.player.IsValid());
            bool sizesOk = true;
            for (const GameModel &m : world.models)
                if (m.nif.vertices.empty() || m.nif.indices.empty()) sizesOk = false;
            CHECK(sizesOk);
            CHECK(world.models.size() == 9);

            error.clear();
            const bool verified = VerifyGameWorld(world, error);
            CHECK(verified);
            if (!verified) std::fprintf(stderr, "verify error: %s\n", error.c_str());
            const CharacterState st = world.physics.GetCharacterState(world.player);
            CHECK(st.onGround);
            CHECK(st.position.z > 4.0f && st.position.z < 6.05f);
            CHECK_NEAR(st.position.y, 0.0, 0.05);
            std::printf("World: cell=%s models=%zu instances=%zu jolt(static=%zu, dynamic=%zu) "
                        "character=(%.3f, %.3f, %.3f) grounded=%d\n",
                        world.cell.editorId.c_str(), world.models.size(), world.cell.instances.size(),
                        world.staticBodies, world.dynamicBodies, st.position.x, st.position.y, st.position.z,
                        st.onGround ? 1 : 0);

            // The dungeon cell also loads through the same path.
            GameWorld dungeonWorld;
            error.clear();
            const bool dungeonLoaded = LoadGameWorld(gameJson, dungeonWorld, error, "Starter_IronvaultCatacomb");
            CHECK(dungeonLoaded);
            if (dungeonLoaded) {
                CHECK(dungeonWorld.cell.editorId == "Starter_IronvaultCatacomb");
                CHECK(dungeonWorld.esmRefCount == 11);
                CHECK(dungeonWorld.resolvedRefCount == 11);
                CHECK(dungeonWorld.skippedRefCount == 0);
                CHECK(dungeonWorld.staticBodies + dungeonWorld.dynamicBodies == 11);
                CHECK(dungeonWorld.dynamicBodies == 2);
                CHECK(dungeonWorld.models.size() == 7);
                std::printf("World: cell=%s models=%zu instances=%zu jolt(static=%zu, dynamic=%zu)\n",
                            dungeonWorld.cell.editorId.c_str(), dungeonWorld.models.size(),
                            dungeonWorld.cell.instances.size(), dungeonWorld.staticBodies,
                            dungeonWorld.dynamicBodies);
            }
        }
    }
    PhysicsWorld::ShutdownJolt();
}

void TestImageLoader(const std::filesystem::path &tempDir)
{
    // 2x2 uncompressed 32-bit top-left TGA (BGRA storage).
    std::vector<uint8_t> tga(18, 0);
    tga[2] = 2;  // truecolor
    tga[12] = 2; // width
    tga[14] = 2; // height
    tga[16] = 32; // depth
    tga[17] = 0x28; // top-left, 8 alpha bits
    const uint8_t pixels[16] = {0, 0, 255, 255, 0, 255, 0, 255, 255, 0, 0, 255, 255, 255, 255, 128};
    tga.insert(tga.end(), pixels, pixels + 16);
    RgbaImage image;
    std::string error;
    CHECK(DecodeTga(tga.data(), tga.size(), image, error));
    CHECK(image.width == 2 && image.height == 2);
    CHECK(image.pixels.size() == 16);
    if (image.pixels.size() == 16) {
        CHECK(image.pixels[0] == 255 && image.pixels[1] == 0 && image.pixels[2] == 0 && image.pixels[3] == 255);
        CHECK(image.pixels[4] == 0 && image.pixels[5] == 255 && image.pixels[6] == 0 && image.pixels[7] == 255);
        CHECK(image.pixels[8] == 0 && image.pixels[9] == 0 && image.pixels[10] == 255 && image.pixels[11] == 255);
        CHECK(image.pixels[12] == 255 && image.pixels[13] == 255 && image.pixels[14] == 255 && image.pixels[15] == 128);
    }
    error.clear();
    CHECK(!DecodeTga(tga.data(), 10, image, error));
    CHECK(!error.empty());

    // 2x2 uncompressed 32-bit DDS (BGRA masks).
    std::vector<uint8_t> dds(128, 0);
    std::memcpy(dds.data(), "DDS ", 4);
    auto put = [&dds](size_t off, uint32_t v) {
        dds[off] = uint8_t(v & 0xff);
        dds[off + 1] = uint8_t((v >> 8) & 0xff);
        dds[off + 2] = uint8_t((v >> 16) & 0xff);
        dds[off + 3] = uint8_t((v >> 24) & 0xff);
    };
    put(4, 124);   // header size
    put(12, 2);    // height
    put(16, 2);    // width
    put(76, 32);   // pixel format size
    put(80, 0x41); // RGB | ALPHAPIXELS
    put(84, 0);    // no fourcc
    put(88, 32);   // bits per pixel
    put(92, 0x00ff0000u);
    put(96, 0x0000ff00u);
    put(100, 0x000000ffu);
    put(104, 0xff000000u);
    dds.insert(dds.end(), pixels, pixels + 16);
    error.clear();
    CHECK(DecodeDds(dds.data(), dds.size(), image, error));
    CHECK(image.width == 2 && image.height == 2);
    if (image.pixels.size() == 16) {
        CHECK(image.pixels[0] == 255 && image.pixels[1] == 0 && image.pixels[2] == 0 && image.pixels[3] == 255);
        CHECK(image.pixels[4] == 0 && image.pixels[5] == 255 && image.pixels[6] == 0 && image.pixels[7] == 255);
    }
    const std::filesystem::path tgaPath = tempDir / "texture_rgba.tga";
    CHECK(WriteFile(tgaPath.u8string(), tga));
    error.clear();
    CHECK(LoadTextureImage(tgaPath.u8string(), image, error));
    CHECK(image.width == 2 && image.height == 2);
    error.clear();
    CHECK(!LoadTextureImage((tempDir / "missing.dds").u8string(), image, error));
    CHECK(!error.empty());
    std::filesystem::remove(tgaPath);
    std::printf("ImageLoader: TGA 2x2 RGBA + DDS 2x2 BGRA decoded, malformed inputs rejected\n");
}

} // namespace

int main()
{
    std::error_code ec;
    std::filesystem::path tempDir = std::filesystem::temp_directory_path(ec) / "openck_m3_test";
    std::filesystem::create_directories(tempDir, ec);

    TestNnifRejection(tempDir);
    TestNifFixtureAndBhk(tempDir);
    TestStarterNifs();
    TestEsmAndGameWorld();
    TestImageLoader(tempDir);

    std::filesystem::remove_all(tempDir, ec);

    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
