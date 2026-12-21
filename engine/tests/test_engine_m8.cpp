// Standalone M8 test (no QtTest): TES3 ESM, TES3 BSA, NetImmerse 4.0.0.2 NIF,
// zero-Qt GameWorld BSA fallback and Morrowind OwnershipGuard checks.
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

Bytes StringBytes(const std::string &s)
{
    Bytes out;
    out.Str(s);
    return out;
}

void AddTes3Sub(Bytes &record, const char *tag, const Bytes &payload)
{
    record.Str(std::string(tag, 4));
    record.U32(static_cast<uint32_t>(payload.b.size()));
    record.Append(payload);
}

void AddTes3Record(Bytes &out, const char *tag, const Bytes &payload, uint32_t flags = 0)
{
    out.Str(std::string(tag, 4));
    out.U32(static_cast<uint32_t>(payload.b.size()));
    out.U32(0);
    out.U32(flags);
    out.Append(payload);
}

void AppendTes3Header(Bytes &out, const std::vector<std::string> &masters = {})
{
    Bytes payload;
    Bytes hedr;
    hedr.F32(1.2f);
    hedr.U32(1);
    hedr.U32(0);
    AddTes3Sub(payload, "HEDR", hedr);
    for (const std::string &master : masters)
        AddTes3Sub(payload, "MAST", StringBytes(master));
    AddTes3Record(out, "TES3", payload);
}

void AddTes3Object(Bytes &out, const char *type, const char *editorId, const char *fullName, const char *modelPath)
{
    Bytes payload;
    AddTes3Sub(payload, "NAME", StringBytes(editorId));
    if (fullName != nullptr && fullName[0] != '\0')
        AddTes3Sub(payload, "FNAM", StringBytes(fullName));
    if (modelPath != nullptr && modelPath[0] != '\0')
        AddTes3Sub(payload, "MODL", StringBytes(modelPath));
    AddTes3Record(out, type, payload);
}

void AddTes3CellRef(Bytes &cell, uint32_t refNum, const char *baseEditorId, float x, float y, float z, float rx,
                    float ry, float rz, float scale, const char *destCell, float dx, float dy, float dz, float drz)
{
    Bytes frmr;
    frmr.U32(refNum);
    AddTes3Sub(cell, "FRMR", frmr);
    AddTes3Sub(cell, "NAME", StringBytes(baseEditorId));
    if (scale != 1.0f) {
        Bytes xscl;
        xscl.F32(scale);
        AddTes3Sub(cell, "XSCL", xscl);
    }
    Bytes data;
    data.F32(x);
    data.F32(y);
    data.F32(z);
    data.F32(rx);
    data.F32(ry);
    data.F32(rz);
    AddTes3Sub(cell, "DATA", data);
    if (destCell != nullptr && destCell[0] != '\0') {
        Bytes dodt;
        dodt.F32(dx);
        dodt.F32(dy);
        dodt.F32(dz);
        dodt.F32(0.0f);
        dodt.F32(0.0f);
        dodt.F32(drz);
        AddTes3Sub(cell, "DODT", dodt);
        AddTes3Sub(cell, "DNAM", StringBytes(destCell));
    }
}

std::vector<uint8_t> BuildTes3FullEsm()
{
    Bytes out;
    AppendTes3Header(out);
    AddTes3Object(out, "STAT", "TestFloorStat", "Test Floor", "meshes/test/floor.nif");
    AddTes3Object(out, "NPC_", "TestNpc", "Test NPC", "meshes/test/npc.nif");
    AddTes3Object(out, "DOOR", "TestDoor", "Test Door", "meshes/test/door.nif");
    AddTes3Object(out, "CONT", "TestChest", "Test Chest", "meshes/test/chest.nif");
    AddTes3Object(out, "WEAP", "TestBlade", "Test Blade", "meshes/test/blade.nif");
    AddTes3Object(out, "ARMO", "TestArmor", "Test Armor", "meshes/test/armor.nif");
    AddTes3Object(out, "ALCH", "TestPotion", "Test Potion", "meshes/test/potion.nif");

    {
        Bytes cell;
        AddTes3Sub(cell, "NAME", StringBytes("TestCell"));
        Bytes data;
        data.U32(1);
        data.I32(-1);
        data.I32(-1);
        AddTes3Sub(cell, "DATA", data);
        AddTes3Sub(cell, "FNAM", StringBytes("Test Cell"));
        AddTes3CellRef(cell, 1, "TestFloorStat", 0, 0, 0, 0, 0, 0, 1.0f, nullptr, 0, 0, 0, 0);
        AddTes3CellRef(cell, 2, "TestDoor", 0, 560, 0, 0, 0, 0, 1.5f, "DestCell", 0, -450, 0, 1.57f);
        AddTes3Record(out, "CELL", cell);
    }
    {
        Bytes cell;
        AddTes3Sub(cell, "NAME", StringBytes("DestCell"));
        Bytes data;
        data.U32(1);
        data.I32(-1);
        data.I32(-1);
        AddTes3Sub(cell, "DATA", data);
        AddTes3CellRef(cell, 1, "TestNpc", 10, 20, 30, 0, 0, 0, 1.0f, nullptr, 0, 0, 0, 0);
        AddTes3Record(out, "CELL", cell);
    }
    return out.b;
}

std::vector<uint8_t> BuildTes3MinimalCellEsm(const std::string &modelPath)
{
    Bytes out;
    AppendTes3Header(out);
    AddTes3Object(out, "STAT", "FloorStat", "Floor", modelPath.c_str());
    Bytes cell;
    AddTes3Sub(cell, "NAME", StringBytes("TestCell"));
    Bytes data;
    data.U32(1);
    data.I32(-1);
    data.I32(-1);
    AddTes3Sub(cell, "DATA", data);
    AddTes3CellRef(cell, 1, "FloorStat", 0, 0, 0, 0, 0, 0, 1.0f, nullptr, 0, 0, 0, 0);
    AddTes3Record(out, "CELL", cell);
    return out.b;
}

void AddNif4String(Bytes &out, const std::string &s)
{
    out.U32(static_cast<uint32_t>(s.size()));
    out.Str(s);
}

void AddNif4Record(Bytes &out, const char *type, const Bytes &payload)
{
    AddNif4String(out, type);
    out.Append(payload);
}

void AddNif4ObjectNet(Bytes &b, const char *name)
{
    AddNif4String(b, name);
    b.I32(-1); // extra data ref
    b.I32(-1); // controller ref
}

void AddNif4AVObject(Bytes &b, const std::vector<int32_t> &properties)
{
    b.U16(0); // flags
    b.F32(0);
    b.F32(0);
    b.F32(0); // translation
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

std::vector<uint8_t> BuildNetImmerse4Nif()
{
    Bytes out;
    const std::string line = "NetImmerse File Format, Version 4.0.0.2\n";
    out.Str(line);
    out.U32(0x04000002u);
    out.U32(6); // records

    {
        Bytes node;
        AddNif4ObjectNet(node, "TestRoot");
        AddNif4AVObject(node, {3, 5});
        node.U32(1);
        node.I32(1); // child NiTriShape
        node.U32(0); // effects
        AddNif4Record(out, "NiNode", node);
    }
    {
        Bytes shape;
        AddNif4ObjectNet(shape, "TestShape");
        AddNif4AVObject(shape, {});
        shape.I32(2); // data
        shape.I32(-1); // skin
        AddNif4Record(out, "NiTriShape", shape);
    }
    {
        Bytes data;
        data.U16(3); // vertices
        data.I32(1); // has vertices
        const float verts[9] = {0, 0, 0, 100, 0, 0, 0, 100, 0};
        for (float v : verts)
            data.F32(v);
        data.I32(1); // has normals
        for (int i = 0; i < 3; ++i) {
            data.F32(0);
            data.F32(0);
            data.F32(1);
        }
        data.F32(33.33f);
        data.F32(33.33f);
        data.F32(0.0f);
        data.F32(70.71f); // bounding sphere
        data.I32(1); // has colors
        for (int i = 0; i < 3; ++i) {
            data.F32(1.0f);
            data.F32(0.5f);
            data.F32(0.25f);
            data.F32(1.0f);
        }
        data.U16(1); // dataFlags = UV set count
        data.I32(1); // has UV
        const float uvs[6] = {0, 0, 1, 0, 0, 1};
        for (float v : uvs)
            data.F32(v);
        data.U16(1); // triangles
        data.U32(3); // indices
        data.U16(0);
        data.U16(1);
        data.U16(2);
        data.U16(0); // match groups
        AddNif4Record(out, "NiTriShapeData", data);
    }
    {
        Bytes tex;
        AddNif4ObjectNet(tex, "TestTex");
        tex.U16(0); // flags
        tex.U32(2); // apply mode
        tex.U32(7); // texture slots
        tex.I32(1); // slot 0 enabled
        tex.I32(4); // NiSourceTexture block
        tex.U32(3); // clamp
        tex.U32(2); // filter
        tex.U32(0); // UV set
        tex.Zeros(4 + 2);
        for (int i = 1; i < 7; ++i)
            tex.I32(0); // remaining slots disabled
        AddNif4Record(out, "NiTexturingProperty", tex);
    }
    {
        Bytes src;
        AddNif4ObjectNet(src, "TestSource");
        src.U8(1); // external texture
        AddNif4String(src, "textures/test.tga");
        src.U32(2);
        src.U32(1);
        src.U32(1); // format prefs
        src.U8(1); // static
        AddNif4Record(out, "NiSourceTexture", src);
    }
    {
        Bytes mat;
        AddNif4ObjectNet(mat, "TestMat");
        mat.U16(0); // flags
        const float colors[12] = {1, 1, 1, 0.8f, 0.7f, 0.6f, 0.2f, 0.2f, 0.2f, 0, 0, 0};
        for (float v : colors)
            mat.F32(v);
        mat.F32(10.0f); // glossiness
        mat.F32(1.0f);  // alpha
        AddNif4Record(out, "NiMaterialProperty", mat);
    }
    out.U32(1); // roots
    out.I32(0);
    return out.b;
}

std::vector<uint8_t> BuildTga1x1()
{
    Bytes tga;
    tga.U8(0); // id length
    tga.U8(0); // color map type
    tga.U8(2); // truecolor
    tga.Zeros(5); // color map spec
    tga.U16(0);
    tga.U16(0); // origin
    tga.U16(1);
    tga.U16(1); // 1x1
    tga.U8(32);  // depth
    tga.U8(0x28); // top-left, 8 alpha bits
    tga.U8(0);
    tga.U8(0);
    tga.U8(255);
    tga.U8(255); // BGRA red
    return tga.b;
}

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

bool WriteText(const std::filesystem::path &path, const std::string &text)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(out);
}

void TestTes3Esm(const std::filesystem::path &tempDir)
{
    const std::vector<uint8_t> bytes = BuildTes3FullEsm();
    EsmPlugin esm;
    std::string error;
    const bool parsed = EsmReader::Parse(bytes.data(), bytes.size(), esm, error);
    CHECK(parsed);
    if (!parsed)
        std::fprintf(stderr, "TES3 ESM parse error: %s\n", error.c_str());
    CHECK(esm.cells.size() == 2);
    CHECK(esm.objects.size() == 7);
    const EsmCell *cell = esm.FindCell("TestCell");
    CHECK(cell != nullptr);
    if (cell != nullptr) {
        CHECK(cell->fullName == "Test Cell");
        CHECK(cell->flags == 1);
        CHECK(cell->gridX == -1 && cell->gridY == -1);
        CHECK(cell->refs.size() == 2);
        if (cell->refs.size() == 2) {
            const EsmRef &floor = cell->refs[0];
            CHECK(floor.baseEditorId == "TestFloorStat");
            const EsmObject *floorObj = esm.FindObject(floor.baseFormId);
            CHECK(floorObj != nullptr && floorObj->type == "STAT" && floorObj->editorId == "TestFloorStat");
            CHECK(floorObj != nullptr && floorObj->modelPath == "meshes/test/floor.nif");
            CHECK_NEAR(floor.position.x, 0.0f, 1e-5);
            CHECK_NEAR(floor.scale, 1.0f, 1e-5);

            const EsmRef &door = cell->refs[1];
            const EsmObject *doorObj = esm.FindObject(door.baseFormId);
            CHECK(doorObj != nullptr && doorObj->type == "DOOR" && doorObj->fullName == "Test Door");
            CHECK_NEAR(door.position.y, 560.0f, 1e-4);
            CHECK_NEAR(door.scale, 1.5f, 1e-5);
            CHECK(door.hasXtel);
            CHECK(door.xtelCellEditorId == "DestCell");
            CHECK_NEAR(door.xtelPosition.y, -450.0f, 1e-4);
            CHECK_NEAR(door.xtelRotation.z, 1.57f, 1e-5);
        }
    }
    const EsmCell *dest = esm.FindCell("DestCell");
    CHECK(dest != nullptr && dest->refs.size() == 1);
    if (dest != nullptr && dest->refs.size() == 1) {
        const EsmObject *npc = esm.FindObject(dest->refs[0].baseFormId);
        CHECK(npc != nullptr && npc->type == "NPC_" && npc->editorId == "TestNpc");
        CHECK_NEAR(dest->refs[0].position.z, 30.0f, 1e-4);
    }

    // Other TES3 object categories resolve too.
    for (const char *type : {"WEAP", "ARMO", "ALCH", "CONT"}) {
        bool found = false;
        for (const EsmObject &obj : esm.objects) {
            if (obj.type == type && !obj.modelPath.empty())
                found = true;
        }
        CHECK(found);
    }

    const std::filesystem::path esmPath = tempDir / "morrowind_test.esm";
    CHECK(WriteBytes(esmPath, bytes));
    EsmPlugin loaded;
    error.clear();
    CHECK(EsmReader::LoadFile(esmPath.u8string(), loaded, error));
    CHECK(loaded.cells.size() == 2);

    EsmPlugin bad;
    error.clear();
    CHECK(!EsmReader::Parse(bytes.data(), 20, bad, error));
    CHECK(!error.empty());
    error.clear();
    CHECK(!EsmReader::Parse(bytes.data(), bytes.size() - 3, bad, error));
    CHECK(!error.empty());

    std::printf("TES3 ESM: cells=2 objects=7 refs=3 doorDODT=ok XSCL=1.50 truncated=rejected\n");
}

void TestTes3Bsa(const std::filesystem::path &tempDir)
{
    const std::vector<uint8_t> nif = BuildNetImmerse4Nif();
    const std::vector<uint8_t> tga = BuildTga1x1();
    const std::vector<uint8_t> archive = BuildTes3Bsa({
        {"Meshes\\Test\\Floor.NIF", nif},
        {"textures/test.tga", tga},
    });

    BsaReader bsa;
    std::string error;
    CHECK(bsa.LoadMemory(archive.data(), archive.size(), &error));
    if (!error.empty())
        std::fprintf(stderr, "BSA load error: %s\n", error.c_str());
    CHECK(bsa.IsLoaded());
    CHECK(bsa.EntryCount() == 2);
    CHECK(bsa.Contains("meshes/test/floor.nif"));
    CHECK(bsa.Contains("MESHES\\TEST\\FLOOR.NIF"));
    CHECK(bsa.Contains("Textures/Test.TGA"));
    CHECK(!bsa.Contains("meshes/test/missing.nif"));

    std::vector<uint8_t> extracted;
    error.clear();
    CHECK(bsa.Extract("meshes\\test\\floor.nif", extracted, &error));
    CHECK(extracted == nif);
    error.clear();
    CHECK(bsa.Extract("TEXTURES/TEST.TGA", extracted, &error));
    CHECK(extracted == tga);
    RgbaImage image;
    error.clear();
    CHECK(DecodeTextureMemory(extracted.data(), extracted.size(), image, error));
    CHECK(image.width == 1 && image.height == 1);
    CHECK(image.pixels.size() == 4 && image.pixels[0] == 255 && image.pixels[1] == 0 && image.pixels[2] == 0 &&
          image.pixels[3] == 255);
    error.clear();
    CHECK(!bsa.Extract("nope.nif", extracted, &error));
    CHECK(!error.empty());

    const std::filesystem::path bsaPath = tempDir / "test.bsa";
    CHECK(WriteBytes(bsaPath, archive));
    BsaReader fileBsa;
    error.clear();
    CHECK(fileBsa.LoadFile(bsaPath.u8string(), &error));
    CHECK(fileBsa.Contains("textures/test.tga"));

    BsaReader bad;
    const std::vector<uint8_t> badMagic = {'B', 'S', 'A', 0, 0, 0, 0, 0, 0, 0, 0, 0};
    error.clear();
    CHECK(!bad.LoadMemory(badMagic.data(), badMagic.size(), &error));
    CHECK(!error.empty());
    error.clear();
    CHECK(!bad.LoadMemory(archive.data(), 16, &error));
    CHECK(!error.empty());

    std::printf("TES3 BSA: entries=2 lookupCaseInsensitive=ok textureBytes=%zu texture=%ux%u truncated=rejected\n",
                tga.size(), image.width, image.height);
}

void TestNetImmerse4Nif(const std::filesystem::path &tempDir)
{
    const std::vector<uint8_t> bytes = BuildNetImmerse4Nif();
    NifModel model;
    std::string error;
    const bool parsed = NifReader::Parse(bytes.data(), bytes.size(), model, error);
    CHECK(parsed);
    if (!parsed)
        std::fprintf(stderr, "NetImmerse parse error: %s\n", error.c_str());
    CHECK(model.nifVersion == 0x04000002u);
    CHECK(model.bsVersion == 0);
    CHECK(model.blockCount == 6);
    CHECK(model.shapeCount == 1);
    CHECK(model.vertexCount == 3);
    CHECK(model.triangleCount == 1);
    CHECK(model.vertices.size() == 3);
    CHECK(model.indices.size() == 3);
    CHECK(model.shapes.size() == 1);
    if (model.shapes.size() == 1) {
        CHECK(model.shapes[0].name == "TestShape");
        CHECK(model.shapes[0].diffuseTexture == "textures/test.tga");
        CHECK(model.shapes[0].firstIndex == 0);
        CHECK(model.shapes[0].indexCount == 3);
    }
    if (model.vertices.size() == 3) {
        CHECK_NEAR(model.vertices[0].px, 0.0f, 1e-5);
        CHECK_NEAR(model.vertices[1].px, 1.0f, 1e-5);
        CHECK_NEAR(model.vertices[1].py, 0.0f, 1e-5);
        CHECK_NEAR(model.vertices[2].pz, -1.0f, 1e-5);
        CHECK_NEAR(model.vertices[0].ny, 1.0f, 1e-5);
        CHECK_NEAR(model.vertices[0].g, 0.5f, 1e-5);
        CHECK_NEAR(model.vertices[1].u, 1.0f, 1e-5);
        CHECK_NEAR(model.vertices[2].v, 1.0f, 1e-5);
    }
    CHECK(model.indices == std::vector<uint32_t>({0, 1, 2}));

    const std::filesystem::path nifPath = tempDir / "old_morrowind.nif";
    CHECK(WriteBytes(nifPath, bytes));
    NifModel loaded;
    error.clear();
    CHECK(NifReader::LoadFile(nifPath.u8string(), loaded, error));
    CHECK(loaded.vertexCount == 3);

    // NNIF remains explicitly rejected.
    const std::vector<uint8_t> nnif = {'N', 'N', 'I', 'F', 0, 1, 2, 3, 4, 5, 6, 7};
    NifModel bad;
    error.clear();
    CHECK(!NifReader::Parse(nnif.data(), nnif.size(), bad, error));
    CHECK(error.find("NNIF") != std::string::npos);

    error.clear();
    CHECK(!NifReader::Parse(bytes.data(), bytes.size() / 2, bad, error));
    CHECK(!error.empty());
    {
        std::vector<uint8_t> wrongVersion = bytes;
        const std::string other = "NetImmerse File Format, Version 4.0.0.0\n";
        std::memcpy(wrongVersion.data(), other.data(), other.size());
        error.clear();
        CHECK(!NifReader::Parse(wrongVersion.data(), wrongVersion.size(), bad, error));
        CHECK(!error.empty());
    }

    std::printf("NetImmerse 4.0.0.2: blocks=6 verts=3 tris=1 texture='%s' normals=ok NNIF=rejected\n",
                model.shapes.empty() ? "" : model.shapes[0].diffuseTexture.c_str());
}

void TestGameWorldBsaFallback(const std::filesystem::path &tempDir)
{
    const std::filesystem::path gameDir = tempDir / "game_bsa";
    const std::filesystem::path dataDir = gameDir / "Data";
    const std::vector<uint8_t> nif = BuildNetImmerse4Nif();
    const std::vector<uint8_t> esm = BuildTes3MinimalCellEsm("meshes/test/floor.nif");
    const std::vector<uint8_t> tga = BuildTga1x1();
    CHECK(WriteBytes(dataDir / "test.esm", esm));
    CHECK(WriteBytes(dataDir / "Morrowind.bsa", BuildTes3Bsa({{"meshes\\test\\floor.nif", nif}})));
    CHECK(WriteBytes(dataDir / "Patch.bsa", BuildTes3Bsa({{"textures\\test.tga", tga}})));
    const std::string gameJson =
        "{\n"
        "  \"title\": \"Morrowind BSA Test\",\n"
        "  \"genre\": \"rpg\",\n"
        "  \"plugin\": \"test.esm\",\n"
        "  \"dataDir\": \"Data\",\n"
        "  \"startCell\": \"TestCell\",\n"
        "  \"windowWidth\": 1280,\n"
        "  \"windowHeight\": 720\n"
        "}\n";
    CHECK(WriteText(gameDir / "game.json", gameJson));

    GameWorld world;
    std::string error;
    const bool loaded = LoadGameWorld((gameDir / "game.json").u8string(), world, error);
    CHECK(loaded);
    if (!loaded)
        std::fprintf(stderr, "GameWorld BSA load error: %s\n", error.c_str());
    CHECK(world.bsaArchives.size() == 2);
    if (world.bsaArchives.size() == 2) {
        const std::string firstArchive = world.bsaArchives[0].Path();
        CHECK(firstArchive.find("Morrowind.bsa") != std::string::npos);
        CHECK(world.bsaArchives[1].Contains("textures/test.tga"));
    }
    CHECK(world.models.size() == 1);
    CHECK(world.resolvedRefCount == 1);
    CHECK(world.cell.instances.size() == 1);
    if (world.models.size() == 1) {
        CHECK(world.models[0].nif.vertexCount == 3);
        CHECK(world.models[0].path.find("Morrowind.bsa:") != std::string::npos);
    }
    std::printf("GameWorld BSA fallback: archives=%zu models=%zu instances=%zu path='%s'\n", world.bsaArchives.size(),
                world.models.size(), world.cell.instances.size(),
                world.models.empty() ? "" : world.models[0].path.c_str());
}

void TestOwnershipGuard(const std::filesystem::path &tempDir)
{
    // Original standalone TES3 plugin is allowed with no retail dependency.
    {
        Bytes standalone;
        AppendTes3Header(standalone);
        const std::filesystem::path path = tempDir / "StandaloneMorrowindMod.esm";
        CHECK(WriteBytes(path, standalone.b));
        const OwnershipResult res = OwnershipGuard::VerifyExecutionAllowed(path.u8string());
        CHECK(res.allowed);
        CHECK(!res.retailRequired);
    }

    const std::filesystem::path mwPath = tempDir / "Morrowind.esm";
    Bytes retail;
    AppendTes3Header(retail);
    CHECK(WriteBytes(mwPath, retail.b));
    const OwnershipResult direct = OwnershipGuard::VerifyExecutionAllowed(mwPath.u8string());
    CHECK(direct.retailRequired);
    if (direct.allowed) {
        std::printf("OwnershipGuard: licensed Morrowind install detected; unowned block check skipped\n");
    } else {
        CHECK(!direct.allowed);
        CHECK(direct.requiredGame == "Morrowind");
        CHECK(direct.matchedRetailMaster == "Morrowind.esm");
        CHECK(direct.reason.find("Ownership") != std::string::npos ||
              direct.reason.find("ownership") != std::string::npos);
    }

    // Disguised TES3 mod that depends on Morrowind.esm through MAST.
    const std::filesystem::path modPath = tempDir / "DisguisedTotalConversion.esm";
    Bytes mod;
    AppendTes3Header(mod, {"Morrowind.esm"});
    CHECK(WriteBytes(modPath, mod.b));
    const OwnershipInspection inspect = OwnershipGuard::InspectPluginDependencies(modPath.u8string());
    CHECK(inspect.readable);
    CHECK(inspect.isTes3);
    bool hasMaster = false;
    for (const std::string &master : inspect.masterNames) {
        if (master == "Morrowind.esm")
            hasMaster = true;
    }
    CHECK(hasMaster);
    const OwnershipResult disguised = OwnershipGuard::VerifyExecutionAllowed(modPath.u8string());
    CHECK(disguised.retailRequired);
    if (disguised.allowed) {
        std::printf("OwnershipGuard: licensed Morrowind install detected; disguised mod block skipped\n");
    } else {
        CHECK(!disguised.allowed);
        CHECK(disguised.requiredGame == "Morrowind");
    }

    // Optional non-fatal real-asset smoke load when a licensed Morrowind install exists.
    const std::vector<OwnershipInstall> installs = OwnershipGuard::ScanLicensedInstalls();
    const OwnershipInstall *mwInstall = nullptr;
    for (const OwnershipInstall &inst : installs) {
        if (inst.game == "Morrowind") {
            mwInstall = &inst;
            break;
        }
    }
    if (mwInstall == nullptr) {
        std::printf("Morrowind smoke: skipped (no licensed local Morrowind install detected)\n");
    } else {
        const std::filesystem::path realEsm = std::filesystem::u8path(mwInstall->dataPath) / "Morrowind.esm";
        std::error_code ec;
        if (!std::filesystem::is_regular_file(realEsm, ec)) {
            std::printf("Morrowind smoke: skipped (licensed install has no Morrowind.esm at '%s')\n",
                        realEsm.u8string().c_str());
        } else {
            EsmPlugin realPlugin;
            std::string smokeError;
            if (EsmReader::LoadFile(realEsm.u8string(), realPlugin, smokeError)) {
                const EsmCell *first = nullptr;
                for (const EsmCell &cell : realPlugin.cells) {
                    if (!cell.refs.empty() && cell.editorId.rfind("Cell_", 0) != 0) {
                        first = &cell;
                        break;
                    }
                }
                if (first == nullptr) {
                    for (const EsmCell &cell : realPlugin.cells) {
                        if (!cell.refs.empty()) {
                            first = &cell;
                            break;
                        }
                    }
                }
                if (first == nullptr && !realPlugin.cells.empty())
                    first = &realPlugin.cells.front();
                size_t totalRefs = 0;
                for (const EsmCell &cell : realPlugin.cells)
                    totalRefs += cell.refs.size();
                std::printf("Morrowind smoke: loaded cells=%zu objects=%zu totalRefs=%zu firstCell='%s' refs=%zu\n",
                            realPlugin.cells.size(), realPlugin.objects.size(), totalRefs,
                            first != nullptr ? first->editorId.c_str() : "", first != nullptr ? first->refs.size() : 0);
                const std::filesystem::path realBsa = std::filesystem::u8path(mwInstall->dataPath) / "Morrowind.bsa";
                if (std::filesystem::is_regular_file(realBsa, ec)) {
                    BsaReader bsa;
                    std::string bsaError;
                    if (bsa.LoadFile(realBsa.u8string(), &bsaError)) {
                        std::string target = "meshes/m/probe_journeyman_01.nif";
                        if (!bsa.Contains(target)) {
                            for (const std::string &name : bsa.EntryNames()) {
                                const std::string lower = BsaReader::NormalizePath(name);
                                if (lower.size() >= 4 &&
                                    lower.compare(lower.size() - 4, 4, ".nif") == 0) {
                                    target = name;
                                    break;
                                }
                            }
                        }
                        std::vector<uint8_t> nifBytes;
                        if (!target.empty() && bsa.Extract(target, nifBytes, nullptr)) {
                            NifModel realModel;
                            std::string nifError;
                            if (NifReader::Parse(nifBytes.data(), nifBytes.size(), realModel, nifError)) {
                                std::printf("Morrowind BSA/NIF smoke: entries=%zu nif='%s' verts=%u tris=%u shapes=%u\n",
                                            bsa.EntryCount(), target.c_str(), realModel.vertexCount,
                                            realModel.triangleCount, realModel.shapeCount);
                            } else {
                                std::printf("Morrowind BSA/NIF smoke: non-fatal NIF warning for '%s': %s\n",
                                            target.c_str(), nifError.c_str());
                            }
                        }
                    } else {
                        std::printf("Morrowind BSA smoke: non-fatal warning: %s\n", bsaError.c_str());
                    }
                }
            } else {
                std::printf("Morrowind smoke: non-fatal load warning: %s\n", smokeError.c_str());
            }
        }
    }
    std::printf("OwnershipGuard: standalone=allowed Morrowind.esm=%s disguised=%s\n",
                direct.allowed ? "licensed" : "blocked", disguised.allowed ? "licensed" : "blocked");
}

} // namespace

int main()
{
    const std::filesystem::path tempDir = std::filesystem::temp_directory_path() / "openck_m8_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    TestTes3Esm(tempDir);
    TestTes3Bsa(tempDir);
    TestNetImmerse4Nif(tempDir);
    PhysicsWorld::InitializeJolt();
    TestGameWorldBsaFallback(tempDir);
    PhysicsWorld::ShutdownJolt();
    TestOwnershipGuard(tempDir);

    std::filesystem::remove_all(tempDir, ec);
    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
