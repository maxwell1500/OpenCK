// Standalone M37 test: middle-era Gamebryo support in the zero-Qt engine.
// Covers Oblivion BSA v103 (raw + zlib, lazy file-backed), NIF 20.0.0.5
// (bsVersion 11, NiTriShape/NiTriStrips + NiTexturingProperty/NiSourceTexture),
// NIF 20.2.0.7 (bsVersion 34, BSShaderPPLightingProperty/BSShaderTextureSet),
// 20-byte Oblivion vs 24-byte FO3/FNV/Skyrim ESM headers, GameWorld terrain/ref
// loading with grounded spawn and 0 leaked bodies, and OwnershipGuard exit 2.
#include "PhysicsWorld.hpp"
#include "io/BsaReader.hpp"
#include "io/EsmReader.hpp"
#include "io/NifReader.hpp"
#include "render/GameWorld.hpp"
#include "security/OwnershipGuard.hpp"

#include <zlib.h>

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
#include <utility>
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

uint32_t GetU32(const std::vector<uint8_t> &bytes, size_t offset)
{
    if (offset + 4 > bytes.size())
        return 0;
    return uint32_t(bytes[offset]) | (uint32_t(bytes[offset + 1]) << 8) | (uint32_t(bytes[offset + 2]) << 16) |
           (uint32_t(bytes[offset + 3]) << 24);
}

void PutU32(std::vector<uint8_t> &bytes, size_t offset, uint32_t v)
{
    if (offset + 4 > bytes.size())
        return;
    bytes[offset] = static_cast<uint8_t>(v & 0xff);
    bytes[offset + 1] = static_cast<uint8_t>((v >> 8) & 0xff);
    bytes[offset + 2] = static_cast<uint8_t>((v >> 16) & 0xff);
    bytes[offset + 3] = static_cast<uint8_t>((v >> 24) & 0xff);
}

std::vector<uint8_t> PatternBytes(size_t count, uint8_t seed)
{
    std::vector<uint8_t> out(count);
    for (size_t i = 0; i < count; ++i)
        out[i] = static_cast<uint8_t>((i * 37u + seed) % 251u);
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

// ---- BSA v103 (Oblivion) builder ---------------------------------------------

struct BsaSpec {
    std::string folder;
    std::string name;
    std::vector<uint8_t> data;
    bool compressed = false;
};

std::vector<uint8_t> BuildBsa103(uint32_t extraFlags, const std::vector<BsaSpec> &specs)
{
    const uint32_t flags = 0x1u | 0x2u | extraFlags;
    const bool archiveCompress = (extraFlags & 0x4u) != 0;

    struct FolderBuild {
        std::string name;
        std::vector<size_t> files;
    };
    std::vector<FolderBuild> folders;
    for (size_t i = 0; i < specs.size(); ++i) {
        auto it = std::find_if(folders.begin(), folders.end(),
                               [&](const FolderBuild &f) { return f.name == specs[i].folder; });
        if (it == folders.end()) {
            FolderBuild f;
            f.name = specs[i].folder;
            f.files.push_back(i);
            folders.push_back(std::move(f));
        } else {
            it->files.push_back(i);
        }
    }

    std::vector<std::vector<uint8_t>> payloads(specs.size());
    for (size_t i = 0; i < specs.size(); ++i) {
        if (specs[i].compressed) {
            Bytes raw;
            raw.b = specs[i].data;
            const Bytes frame = ZlibCompress(raw);
            Bytes prefix;
            prefix.U32(static_cast<uint32_t>(specs[i].data.size()));
            payloads[i].insert(payloads[i].end(), prefix.b.begin(), prefix.b.end());
            payloads[i].insert(payloads[i].end(), frame.b.begin(), frame.b.end());
        } else {
            payloads[i] = specs[i].data;
        }
    }

    const size_t folderRecordSize = 16u; // Oblivion / v103 and v104
    const size_t folderCount = folders.size();
    const size_t fileCount = specs.size();
    std::vector<size_t> folderBlockOffsets(folderCount, 0);
    size_t cursor = 36u + folderCount * folderRecordSize;
    for (size_t fi = 0; fi < folderCount; ++fi) {
        folderBlockOffsets[fi] = cursor;
        cursor += 1u + folders[fi].name.size() + 1u + folders[fi].files.size() * 16u;
    }
    const size_t fileNamesOffset = cursor;
    size_t fileNamesLength = 0;
    for (const BsaSpec &s : specs)
        fileNamesLength += s.name.size() + 1u;
    const size_t dataStart = fileNamesOffset + fileNamesLength;
    std::vector<size_t> offsets(specs.size(), 0);
    size_t dataCursor = dataStart;
    for (const FolderBuild &f : folders) {
        for (size_t idx : f.files) {
            offsets[idx] = dataCursor;
            dataCursor += payloads[idx].size();
        }
    }
    uint32_t totalFolderNameLength = 0;
    for (const FolderBuild &f : folders)
        totalFolderNameLength += static_cast<uint32_t>(1u + f.name.size() + 1u);

    Bytes out;
    out.U32(0x00415342u);
    out.U32(103u);
    out.U32(36u);
    out.U32(flags);
    out.U32(static_cast<uint32_t>(folderCount));
    out.U32(static_cast<uint32_t>(fileCount));
    out.U32(totalFolderNameLength);
    out.U32(static_cast<uint32_t>(fileNamesLength));
    out.U32(0u);
    for (size_t fi = 0; fi < folderCount; ++fi) {
        out.U64(BsaReader::HashSSEPath(folders[fi].name, true));
        out.U32(static_cast<uint32_t>(folders[fi].files.size()));
        const uint64_t storedOffset = folderBlockOffsets[fi] + fileNamesLength;
        out.U32(static_cast<uint32_t>(storedOffset));
    }
    for (size_t fi = 0; fi < folderCount; ++fi) {
        out.U8(static_cast<uint8_t>(folders[fi].name.size() + 1u));
        out.Str(folders[fi].name);
        out.U8(0);
        for (size_t idx : folders[fi].files) {
            const BsaSpec &s = specs[idx];
            out.U64(BsaReader::HashSSEPath(s.name));
            const bool invert = s.compressed != archiveCompress;
            const uint32_t rawSize =
                static_cast<uint32_t>(payloads[idx].size()) | (invert ? 0x40000000u : 0u);
            out.U32(rawSize);
            out.U32(static_cast<uint32_t>(offsets[idx]));
        }
    }
    for (const BsaSpec &s : specs) {
        out.Str(s.name);
        out.U8(0);
    }
    for (const FolderBuild &f : folders) {
        for (size_t idx : f.files)
            out.Raw(payloads[idx].data(), payloads[idx].size());
    }
    return out.b;
}

void TestBsaV103(const std::filesystem::path &tempDir)
{
    const std::vector<uint8_t> rawData = PatternBytes(1024, 3);
    const std::vector<uint8_t> packedData = PatternBytes(4096, 7);
    const std::vector<BsaSpec> specs = {
        {"meshes\\m37", "raw.txt", rawData, false},
        {"meshes\\m37", "packed.nif", packedData, true},
    };
    const std::vector<uint8_t> archive = BuildBsa103(0u, specs); // per-file compression bit
    CHECK(GetU32(archive, 0) == 0x00415342u);
    CHECK(GetU32(archive, 4) == 103u);

    const BsaReader::Entry *rawEntry = nullptr;
    const BsaReader::Entry *packedEntry = nullptr;
    BsaReader mem;
    std::string error;
    CHECK(mem.LoadMemory(archive.data(), archive.size(), &error));
    CHECK(error.empty());
    CHECK(mem.IsLoaded());
    CHECK(!mem.IsFileBacked());
    CHECK(mem.EntryCount() == 2u);
    CHECK(mem.Contains("meshes/m37/raw.txt"));
    CHECK(mem.Contains("MESHES\\M37\\PACKED.NIF"));
    CHECK(!mem.Contains("meshes/m37/missing.nif"));
    for (const BsaReader::Entry &e : mem.Entries()) {
        if (e.normalized == "meshes/m37/raw.txt")
            rawEntry = &e;
        if (e.normalized == "meshes/m37/packed.nif")
            packedEntry = &e;
        CHECK(!e.embedFileName);
    }
    CHECK(rawEntry != nullptr && !rawEntry->compressed);
    CHECK(packedEntry != nullptr && packedEntry->compressed);

    std::vector<uint8_t> extracted;
    error.clear();
    CHECK(mem.Extract("meshes/m37/raw.txt", extracted, &error));
    CHECK(extracted == rawData);
    error.clear();
    CHECK(mem.Extract("MESHES\\M37\\PACKED.NIF", extracted, &error));
    CHECK(extracted == packedData);

    // Archive-level compression flag with one compressed and one stored entry.
    const std::vector<BsaSpec> compressedSpecs = {
        {"textures\\m37", "z.dds", packedData, true},
        {"textures\\m37", "stored.dds", rawData, false},
    };
    const std::vector<uint8_t> compressedArchive = BuildBsa103(0x4u, compressedSpecs);
    BsaReader archiveCompressed;
    error.clear();
    CHECK(archiveCompressed.LoadMemory(compressedArchive.data(), compressedArchive.size(), &error));
    error.clear();
    CHECK(archiveCompressed.Extract("textures/m37/z.dds", extracted, &error));
    CHECK(extracted == packedData);
    error.clear();
    CHECK(archiveCompressed.Extract("textures/m37/stored.dds", extracted, &error));
    CHECK(extracted == rawData);

    // Zero-length stored payload is legal in Oblivion archives.
    const std::vector<BsaSpec> emptySpecs = {
        {"menus", "menu_labels.txt", {}, false},
    };
    const std::vector<uint8_t> emptyArchive = BuildBsa103(0u, emptySpecs);
    BsaReader emptyReader;
    error.clear();
    CHECK(emptyReader.LoadMemory(emptyArchive.data(), emptyArchive.size(), &error));
    error.clear();
    CHECK(emptyReader.Extract("menus/menu_labels.txt", extracted, &error));
    CHECK(extracted.empty());

    // File-backed lazy reads: metadata is indexed at LoadFile, payload bytes are
    // reopened and inflated on demand from disk.
    const std::filesystem::path archivePath = tempDir / "m37_v103.bsa";
    CHECK(WriteBytes(archivePath, archive));
    BsaReader disk;
    error.clear();
    CHECK(disk.LoadFile(archivePath.u8string(), &error));
    CHECK(error.empty());
    CHECK(disk.IsLoaded());
    CHECK(disk.IsFileBacked());
    CHECK(disk.Path() == archivePath.u8string());
    CHECK(disk.EntryCount() == 2u);
    error.clear();
    CHECK(disk.Extract("meshes/m37/raw.txt", extracted, &error));
    CHECK(extracted == rawData);
    error.clear();
    CHECK(disk.Extract("meshes/m37/packed.nif", extracted, &error));
    CHECK(extracted == packedData);

    const BsaReader::Entry *diskPacked = nullptr;
    for (const BsaReader::Entry &e : disk.Entries()) {
        if (e.normalized == "meshes/m37/packed.nif")
            diskPacked = &e;
    }
    CHECK(diskPacked != nullptr && diskPacked->compressed);
    if (diskPacked != nullptr) {
        {
            std::fstream file(archivePath, std::ios::binary | std::ios::in | std::ios::out);
            CHECK(static_cast<bool>(file));
            file.seekp(static_cast<std::streamoff>(diskPacked->offset + 4u), std::ios::beg);
            const char zero = 0;
            file.write(&zero, 1);
            CHECK(static_cast<bool>(file));
        }
        error.clear();
        CHECK(!disk.Extract("meshes/m37/packed.nif", extracted, &error));
        CHECK(!error.empty());
        error.clear();
        CHECK(disk.Extract("meshes/m37/raw.txt", extracted, &error));
        CHECK(extracted == rawData);
    }

    int rejected = 0;
    {
        // Truncated archive rejected.
        std::vector<uint8_t> truncated = archive;
        truncated.resize(truncated.size() - 1);
        BsaReader bad;
        error.clear();
        CHECK(!bad.LoadMemory(truncated.data(), truncated.size(), &error));
        CHECK(!error.empty());
        ++rejected;
    }
    {
        // Unsupported version rejected (v102).
        std::vector<uint8_t> badVersion = archive;
        PutU32(badVersion, 4, 102u);
        BsaReader bad;
        error.clear();
        CHECK(!bad.LoadMemory(badVersion.data(), badVersion.size(), &error));
        CHECK(error.find("unsupported BSA version") != std::string::npos);
        ++rejected;
    }
    {
        // Folder table offset past EOF rejected.
        std::vector<uint8_t> badFolder = archive;
        PutU32(badFolder, 8, 0x7fffffffu);
        BsaReader bad;
        error.clear();
        CHECK(!bad.LoadMemory(badFolder.data(), badFolder.size(), &error));
        CHECK(!error.empty());
        ++rejected;
    }
    {
        // Corrupt zlib payload fails on extract (index load still succeeds).
        std::vector<uint8_t> badStream = archive;
        const BsaReader::Entry *entry = nullptr;
        BsaReader idx;
        CHECK(idx.LoadMemory(badStream.data(), badStream.size(), &error));
        for (const BsaReader::Entry &e : idx.Entries()) {
            if (e.normalized == "meshes/m37/packed.nif")
                entry = &e;
        }
        CHECK(entry != nullptr);
        if (entry != nullptr && entry->size > 6) {
            badStream[static_cast<size_t>(entry->offset) + entry->size - 2] ^= 0xffu;
            BsaReader bad;
            error.clear();
            CHECK(bad.LoadMemory(badStream.data(), badStream.size(), &error));
            error.clear();
            CHECK(!bad.Extract("meshes/m37/packed.nif", extracted, &error));
            CHECK(!error.empty());
            ++rejected;
        }
    }
    {
        // Claimed decompressed size mismatch rejected.
        std::vector<uint8_t> badSize = archive;
        const BsaReader::Entry *entry = nullptr;
        BsaReader idx;
        CHECK(idx.LoadMemory(badSize.data(), badSize.size(), &error));
        for (const BsaReader::Entry &e : idx.Entries()) {
            if (e.normalized == "meshes/m37/packed.nif")
                entry = &e;
        }
        if (entry != nullptr) {
            PutU32(badSize, static_cast<size_t>(entry->offset), 123u);
            BsaReader bad;
            error.clear();
            CHECK(bad.LoadMemory(badSize.data(), badSize.size(), &error));
            error.clear();
            CHECK(!bad.Extract("meshes/m37/packed.nif", extracted, &error));
            CHECK(!error.empty());
            ++rejected;
        }
    }
    std::printf("M37 BSA v103: entries=2 raw+zlib lazy=ok corrupt=%d rejected\n", rejected);
}

// ---- Synthetic NIF builders --------------------------------------------------

void ExportString(Bytes &out, const std::string &s)
{
    out.U8(static_cast<uint8_t>(s.size() + 1));
    out.Str(s);
    out.U8(0);
}

void NifSizedString(Bytes &out, const std::string &s)
{
    out.U32(static_cast<uint32_t>(s.size()));
    out.Str(s);
}

void AppendIdentityTransform(Bytes &out)
{
    out.F32(0.0f);
    out.F32(0.0f);
    out.F32(0.0f);
    for (int i = 0; i < 9; ++i)
        out.F32((i % 4) == 0 ? 1.0f : 0.0f);
    out.F32(1.0f);
}

// Common quad geometry in Gamebryo axes (Z-up, game units): flat on XY plane.
void AppendQuadGeometryChannels(Bytes &out, bool fo3Layout)
{
    (void)fo3Layout;
    const float positions[4][3] = {
        {-100.0f, -100.0f, 0.0f}, {100.0f, -100.0f, 0.0f}, {100.0f, 100.0f, 0.0f}, {-100.0f, 100.0f, 0.0f}};
    const float normals[4][3] = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    const float uvs[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};

    out.I32(0); // group id
    out.U16(4); // vertex count
    out.U8(0);  // keep flags
    out.U8(0);  // compress flags
    out.U8(1);  // has vertices
    for (const auto &p : positions) {
        out.F32(p[0]);
        out.F32(p[1]);
        out.F32(p[2]);
    }
    out.U16(1); // flags: one UV set (Oblivion num_uv_sets / FO3 has_uv)
    out.U8(1);  // has normals
    for (const auto &n : normals) {
        out.F32(n[0]);
        out.F32(n[1]);
        out.F32(n[2]);
    }
    // bounding sphere: center + radius
    out.F32(0.0f);
    out.F32(0.0f);
    out.F32(0.0f);
    out.F32(150.0f);
    out.U8(0); // no vertex colors
    for (const auto &uv : uvs) {
        out.F32(uv[0]);
        out.F32(uv[1]);
    }
    out.U16(0);  // consistency flags
    out.I32(-1); // additional data ref
}

void AppendQuadTriangles(Bytes &out)
{
    out.U16(2); // triangle count
    out.U32(6); // triangle point count
    out.U8(1);  // has triangles
    const uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
    for (uint16_t idx : indices)
        out.U16(idx);
    out.U16(0); // match groups
}

void AppendQuadStrip(Bytes &out)
{
    out.U16(2); // declared triangle count
    out.U16(1); // strip count
    out.U16(4); // strip length
    out.U8(1);  // has points
    const uint16_t points[4] = {0, 1, 2, 3};
    for (uint16_t p : points)
        out.U16(p);
}

Bytes MakeOblivionNif20005()
{
    const std::vector<std::string> types = {
        "NiNode",          "NiTriShape",      "NiTriShapeData", "NiTriStrips", "NiTriStripsData",
        "NiTexturingProperty", "NiSourceTexture", "NiMaterialProperty", "NiAlphaProperty", "NiStringExtraData"};
    const std::vector<std::string> roots = {"M37OblivionRoot", "M37OblivionShape", "M37OblivionStrips"};
    (void)roots;

    std::vector<Bytes> payloads(types.size());

    auto appendObjectNet = [](Bytes &out, const std::string &name) {
        NifSizedString(out, name);
        out.U32(0);  // extra data list count
        out.I32(-1); // controller
    };

    // 0: NiNode root
    {
        Bytes &p = payloads[0];
        appendObjectNet(p, "M37OblivionRoot");
        p.U16(0); // flags (u16 for bsVersion 11)
        AppendIdentityTransform(p);
        p.U32(0); // properties
        p.I32(-1); // collision object
        p.U32(2); // children
        p.I32(1);
        p.I32(3);
        p.U32(0); // effects
    }
    // 1: NiTriShape
    {
        Bytes &p = payloads[1];
        appendObjectNet(p, "M37OblivionShape");
        p.U16(0);
        AppendIdentityTransform(p);
        p.U32(3); // properties: texturing, material, alpha
        p.I32(5);
        p.I32(7);
        p.I32(8);
        p.I32(-1); // collision object
        p.I32(2);  // data ref
        p.I32(-1); // skin ref
        p.U8(0);   // MaterialData has_shader
    }
    // 2: NiTriShapeData
    {
        AppendQuadGeometryChannels(payloads[2], false);
        AppendQuadTriangles(payloads[2]);
    }
    // 3: NiTriStrips
    {
        Bytes &p = payloads[3];
        appendObjectNet(p, "M37OblivionStrips");
        p.U16(0);
        AppendIdentityTransform(p);
        p.U32(3);
        p.I32(5);
        p.I32(7);
        p.I32(8);
        p.I32(-1);
        p.I32(4);  // data ref
        p.I32(-1); // skin ref
        p.U8(0);   // MaterialData has_shader
    }
    // 4: NiTriStripsData
    {
        AppendQuadGeometryChannels(payloads[4], false);
        AppendQuadStrip(payloads[4]);
    }
    // 5: NiTexturingProperty
    {
        Bytes &p = payloads[5];
        appendObjectNet(p, "M37OblivionTexProp");
        p.U32(2); // apply mode (modulate)
        p.U32(1); // texture count
        p.U8(1);  // has base texture
        p.I32(6); // source texture ref
        p.U32(3); // clamp mode
        p.U32(2); // filter mode
        p.U32(0); // UV set
        p.U8(0);  // has texture transform
        p.U32(0); // num shader textures
    }
    // 6: NiSourceTexture
    {
        Bytes &p = payloads[6];
        appendObjectNet(p, "M37OblivionTexFile");
        p.U8(1); // external
        NifSizedString(p, "textures\\oblivion\\stone.dds");
        p.I32(-1); // pixel data ref
        p.Zeros(12); // format prefs
        p.U8(1);     // is static
        p.U8(1);     // direct render
    }
    // 7: NiMaterialProperty
    {
        Bytes &p = payloads[7];
        appendObjectNet(p, "M37OblivionMat");
        p.Zeros(24); // ambient + diffuse
        p.Zeros(24); // specular + emissive
        p.F32(10.0f); // glossiness
        p.F32(1.0f);  // alpha
    }
    // 8: NiAlphaProperty (alpha test enabled, threshold 84)
    {
        Bytes &p = payloads[8];
        appendObjectNet(p, "M37OblivionAlpha");
        p.U16(0x0E00);
        p.U8(84);
    }
    // 9: NiStringExtraData helper block
    {
        Bytes &p = payloads[9];
        NifSizedString(p, "M37OblivionExtra");
        NifSizedString(p, "helper payload");
    }

    Bytes out;
    out.Str("Gamebryo File Format, Version 20.0.0.5\n");
    out.U32(0x14000005u);
    out.U8(1);
    out.U32(11); // user version
    out.U32(static_cast<uint32_t>(payloads.size()));
    out.U32(11); // bsVersion (Oblivion)
    ExportString(out, "OpenCK");
    ExportString(out, "");
    ExportString(out, "");
    out.U16(static_cast<uint16_t>(types.size()));
    for (const std::string &t : types)
        NifSizedString(out, t);
    for (uint32_t i = 0; i < payloads.size(); ++i)
        out.U16(static_cast<uint16_t>(i)); // block type indices
    // No block size table and no string table in 20.0.0.5.
    out.U32(0); // groups
    for (const Bytes &p : payloads)
        out.Append(p);
    out.U32(1); // roots
    out.I32(0);
    return out;
}

Bytes MakeFo3Nif20207()
{
    const std::vector<std::string> types = {
        "NiNode", "NiTriShape", "NiTriShapeData", "BSShaderPPLightingProperty", "BSShaderTextureSet",
        "NiAlphaProperty", "BSXFlags"};
    const std::vector<std::string> strings = {"M37Fo3Root", "M37Fo3Shape", "M37Fo3Shader", "M37Fo3Alpha"};
    const std::vector<uint16_t> typeIndices = {0, 1, 2, 3, 4, 5, 6};

    std::vector<Bytes> payloads(types.size());
    auto nameIndex = [&](const char *name) -> uint32_t {
        for (size_t i = 0; i < strings.size(); ++i)
            if (strings[i] == name)
                return static_cast<uint32_t>(i);
        return 0xffffffffu;
    };
    auto appendObjectNet = [&](Bytes &out, uint32_t idx) {
        out.U32(idx); // string table index (20.2.0.7)
        out.U32(0);   // extra data list count
        out.I32(-1);  // controller
    };

    // 0: NiNode
    {
        Bytes &p = payloads[0];
        appendObjectNet(p, nameIndex("M37Fo3Root"));
        p.U32(0); // flags (u32 for bsVersion > 26)
        AppendIdentityTransform(p);
        p.U32(0);  // properties count (bsVersion <= 34)
        p.I32(-1); // collision object
        p.U32(1);  // children
        p.I32(1);
        p.U32(0); // effects
    }
    // 1: NiTriShape
    {
        Bytes &p = payloads[1];
        appendObjectNet(p, nameIndex("M37Fo3Shape"));
        p.U32(0);
        AppendIdentityTransform(p);
        p.U32(2); // properties: shader + alpha
        p.I32(3);
        p.I32(5);
        p.I32(-1); // collision object
        p.I32(2);  // data ref
        p.I32(-1); // skin ref
        // MaterialData: num materials, active material, material needs update.
        p.U32(0);
        p.I32(-1);
        p.U8(0);
    }
    // 2: NiTriShapeData
    {
        AppendQuadGeometryChannels(payloads[2], true);
        AppendQuadTriangles(payloads[2]);
    }
    // 3: BSShaderPPLightingProperty (bsVersion 34 layout)
    {
        Bytes &p = payloads[3];
        appendObjectNet(p, nameIndex("M37Fo3Shader"));
        p.U16(1);        // NiShadeProperty flags
        p.U32(1);        // shader type: default
        p.U32(0);        // shader flags
        p.U32(1);        // shader flags 2
        p.F32(1.0f);     // environment map scale
        p.U32(3);        // texture clamp mode
        p.I32(4);        // texture set ref
        p.F32(0.0f);     // refraction strength
        p.I32(0);        // refraction fire period
        p.F32(4.0f);     // parallax max passes
        p.F32(1.0f);     // parallax scale
    }
    // 4: BSShaderTextureSet
    {
        Bytes &p = payloads[4];
        p.U32(2);
        NifSizedString(p, "textures\\fo3\\metal.dds");
        NifSizedString(p, "");
    }
    // 5: NiAlphaProperty
    {
        Bytes &p = payloads[5];
        appendObjectNet(p, nameIndex("M37Fo3Alpha"));
        p.U16(0x0E00);
        p.U8(64);
    }
    // 6: helper block, unreferenced and skipped via the block size table.
    {
        Bytes &p = payloads[6];
        p.U32(0xDEADBEEFu);
    }

    Bytes out;
    out.Str("Gamebryo File Format, Version 20.2.0.7\n");
    out.U32(0x14020007u);
    out.U8(1);
    out.U32(11); // user version (FO3/FNV)
    out.U32(static_cast<uint32_t>(payloads.size()));
    out.U32(34); // bsVersion (FO3/FNV)
    ExportString(out, "OpenCK");
    ExportString(out, "");
    ExportString(out, "");
    out.U16(static_cast<uint16_t>(types.size()));
    for (const std::string &t : types)
        NifSizedString(out, t);
    for (uint16_t idx : typeIndices)
        out.U16(idx);
    for (const Bytes &p : payloads)
        out.U32(static_cast<uint32_t>(p.b.size()));
    out.U32(static_cast<uint32_t>(strings.size()));
    uint32_t maxLen = 0;
    for (const std::string &s : strings)
        maxLen = std::max<uint32_t>(maxLen, static_cast<uint32_t>(s.size()));
    out.U32(maxLen);
    for (const std::string &s : strings)
        NifSizedString(out, s);
    out.U32(0); // groups
    for (const Bytes &p : payloads)
        out.Append(p);
    out.U32(1); // roots
    out.I32(0);
    return out;
}

void TestOblivionNif(const std::filesystem::path &tempDir)
{
    const Bytes nif = MakeOblivionNif20005();
    NifModel model;
    std::string error;
    const bool parsed = NifReader::Parse(nif.b.data(), nif.b.size(), model, error);
    CHECK(parsed);
    if (!parsed)
        std::fprintf(stderr, "M37 Oblivion NIF parse error: %s\n", error.c_str());
    CHECK(error.empty());
    CHECK(model.nifVersion == 0x14000005u);
    CHECK(model.bsVersion == 11u);
    CHECK(model.blockCount == 10u);
    CHECK(model.rootName == "M37OblivionRoot");
    CHECK(model.shapes.size() == 2u);
    CHECK(model.vertexCount == 8u);
    CHECK(model.triangleCount == 4u);
    CHECK(model.vertices.size() == 8u);
    CHECK(model.indices.size() == 12u);
    CHECK(model.shapes.size() == 2u);
    if (model.shapes.size() == 2u) {
        const NifShape &shape = model.shapes[0];
        CHECK(shape.name == "M37OblivionShape");
        CHECK(shape.diffuseTexture == "textures\\oblivion\\stone.dds");
        CHECK(shape.vertexCount == 4u && shape.indexCount == 6u);
        CHECK(shape.alphaTest);
        CHECK_NEAR(shape.alphaThreshold, 84.0 / 255.0, 1e-4);
        const NifShape &strips = model.shapes[1];
        CHECK(strips.name == "M37OblivionStrips");
        CHECK(strips.diffuseTexture == "textures\\oblivion\\stone.dds");
        CHECK(strips.vertexCount == 4u && strips.indexCount == 6u);
    }
    if (!model.vertices.empty()) {
        // Gamebryo (x, y, z) -> engine (x, z, -y) in metres.
        CHECK_NEAR(model.vertices[0].px, -1.0, 1e-4);
        CHECK_NEAR(model.vertices[0].py, 0.0, 1e-4);
        CHECK_NEAR(model.vertices[0].pz, 1.0, 1e-4);
        CHECK_NEAR(model.vertices[0].nx, 0.0, 1e-4);
        CHECK_NEAR(model.vertices[0].ny, 1.0, 1e-4);
        CHECK_NEAR(model.vertices[0].nz, 0.0, 1e-4);
        CHECK_NEAR(model.vertices[0].u, 0.0, 1e-4);
        CHECK_NEAR(model.vertices[0].v, 0.0, 1e-4);
        CHECK_NEAR(model.vertices[1].u, 1.0, 1e-4);
    }

    const std::filesystem::path path = tempDir / "m37_oblivion_20005.nif";
    CHECK(WriteBytes(path, nif.b));
    NifModel disk;
    error.clear();
    CHECK(NifReader::LoadFile(path.u8string(), disk, error));
    CHECK(disk.shapes.size() == 2u && disk.vertexCount == 8u);

    // Truncated NIF rejected.
    NifModel bad;
    error.clear();
    CHECK(!NifReader::Parse(nif.b.data(), nif.b.size() / 2, bad, error));
    CHECK(!error.empty());

    // Unsupported helper/block type in a size-table-less container is reported
    // honestly instead of silently misparsing the next block.
    {
        Bytes mutated = nif;
        // Overwrite the trailing "NiStringExtraData" type table entry.
        const std::string needle = "NiStringExtraData";
        const std::string repl = "BhkNotSupported";
        const auto it = std::search(mutated.b.begin(), mutated.b.end(), needle.begin(), needle.end());
        CHECK(it != mutated.b.end());
        if (it != mutated.b.end())
            std::memcpy(&*it, repl.data(), repl.size());
        error.clear();
        CHECK(!NifReader::Parse(mutated.b.data(), mutated.b.size(), bad, error));
        CHECK(error.find("BhkNotSupported") != std::string::npos ||
              error.find("unsupported") != std::string::npos);
    }
    std::printf("M37 Oblivion NIF 20.0.0.5: bsVersion=11 shapes=2 verts=8 tris=4 tex='%s' strips+alpha+helpers=ok\n",
                model.shapes.empty() ? "" : model.shapes[0].diffuseTexture.c_str());
}

void TestFo3Nif(const std::filesystem::path &tempDir)
{
    const Bytes nif = MakeFo3Nif20207();
    NifModel model;
    std::string error;
    const bool parsed = NifReader::Parse(nif.b.data(), nif.b.size(), model, error);
    CHECK(parsed);
    if (!parsed)
        std::fprintf(stderr, "M37 FO3 NIF parse error: %s\n", error.c_str());
    CHECK(error.empty());
    CHECK(model.nifVersion == 0x14020007u);
    CHECK(model.bsVersion == 34u);
    CHECK(model.blockCount == 7u);
    CHECK(model.rootName == "M37Fo3Root");
    CHECK(model.shapes.size() == 1u);
    CHECK(model.vertexCount == 4u);
    CHECK(model.triangleCount == 2u);
    CHECK(model.indices.size() == 6u);
    if (!model.shapes.empty()) {
        const NifShape &shape = model.shapes[0];
        CHECK(shape.name == "M37Fo3Shape");
        CHECK(shape.diffuseTexture == "textures\\fo3\\metal.dds");
        CHECK(shape.alphaTest);
        CHECK_NEAR(shape.alphaThreshold, 64.0 / 255.0, 1e-4);
    }
    if (model.vertices.size() == 4u) {
        CHECK_NEAR(model.vertices[0].px, -1.0, 1e-4);
        CHECK_NEAR(model.vertices[0].py, 0.0, 1e-4);
        CHECK_NEAR(model.vertices[0].pz, 1.0, 1e-4);
        CHECK_NEAR(model.vertices[0].ny, 1.0, 1e-4);
        CHECK_NEAR(model.vertices[3].u, 0.0, 1e-4);
        CHECK_NEAR(model.vertices[3].v, 1.0, 1e-4);
    }

    const std::filesystem::path path = tempDir / "m37_fo3_34.nif";
    CHECK(WriteBytes(path, nif.b));
    NifModel disk;
    error.clear();
    CHECK(NifReader::LoadFile(path.u8string(), disk, error));
    CHECK(disk.shapes.size() == 1u && disk.vertexCount == 4u);

    NifModel bad;
    error.clear();
    CHECK(!NifReader::Parse(nif.b.data(), nif.b.size() - 16, bad, error));
    CHECK(!error.empty());

    std::printf("M37 FO3/FNV NIF 20.2.0.7: bsVersion=34 shapes=1 verts=4 tris=2 tex='%s' shader+alpha+helper=ok\n",
                model.shapes.empty() ? "" : model.shapes[0].diffuseTexture.c_str());
}

// ---- TES4-family ESM builders ------------------------------------------------

struct EsmHeaderSpec {
    size_t headerSize = 24;
    float hedrVersion = 1.0f;
    uint16_t formVersion = 0;
};

Bytes MakeTes4Sub(const std::string &tag, const Bytes &body)
{
    Bytes out;
    out.Str(tag);
    out.U16(static_cast<uint16_t>(body.b.size()));
    out.Append(body);
    return out;
}

Bytes MakeTes4SubU8(const std::string &tag, uint8_t v)
{
    Bytes body;
    body.U8(v);
    return MakeTes4Sub(tag, body);
}

Bytes MakeTes4SubU32(const std::string &tag, uint32_t v)
{
    Bytes body;
    body.U32(v);
    return MakeTes4Sub(tag, body);
}

Bytes MakeTes4SubStr(const std::string &tag, const std::string &text)
{
    Bytes body;
    body.ZStr(text);
    return MakeTes4Sub(tag, body);
}

Bytes MakeTes4Record(const EsmHeaderSpec &spec, const std::string &type, uint32_t formId, uint32_t flags,
                     const Bytes &payload)
{
    Bytes out;
    out.Str(type);
    out.U32(static_cast<uint32_t>(payload.b.size()));
    out.U32(flags);
    out.U32(formId);
    out.U32(0); // vc day/month/last/curr user
    if (spec.headerSize == 24) {
        out.U16(spec.formVersion);
        out.U16(0);
    }
    out.Append(payload);
    return out;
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

Bytes MakeTes4Grup(const EsmHeaderSpec &spec, const std::array<uint8_t, 4> &label, uint32_t groupType,
                   const Bytes &children)
{
    Bytes out;
    out.Str("GRUP");
    out.U32(static_cast<uint32_t>(spec.headerSize + children.b.size()));
    out.Raw(label.data(), 4);
    out.U32(groupType);
    out.Zeros(spec.headerSize == 24 ? 8 : 4);
    out.Append(children);
    return out;
}

Bytes MakeTes4HeaderPayload(const EsmHeaderSpec &spec)
{
    Bytes hedr;
    hedr.F32(spec.hedrVersion);
    hedr.U32(0);
    hedr.U32(0x800);
    Bytes payload;
    payload.Append(MakeTes4Sub("HEDR", hedr));
    return payload;
}

void AppendVhgtFlat33(Bytes &payload, float heightOffsetUnits)
{
    Bytes body;
    body.F32(heightOffsetUnits);
    body.Zeros(33u * 33u);
    body.Zeros(3);
    payload.Append(MakeTes4Sub("VHGT", body));
    Bytes vnml;
    for (int i = 0; i < 33 * 33; ++i) {
        vnml.U8(0);
        vnml.U8(0);
        vnml.U8(127);
    }
    payload.Append(MakeTes4Sub("VNML", vnml));
}

constexpr uint32_t kM37WorldspaceFormId = 0x3Cu;
constexpr uint32_t kM37StatFormId = 0x5001u;
constexpr uint32_t kM37CellFormId = 0x2001u;
constexpr uint32_t kM37RefFormId = 0x6001u;
constexpr uint32_t kM37LandFormId = 0x4001u;

std::vector<uint8_t> BuildSyntheticWorldPlugin(const EsmHeaderSpec &spec, const std::string &cellEditorId,
                                               const std::string &modelPath, bool statQuirkFlag)
{
    Bytes out;
    out.Append(MakeTes4Record(spec, "TES4", 0, 0, MakeTes4HeaderPayload(spec)));

    Bytes statPayload;
    statPayload.Append(MakeTes4SubStr("EDID", "M37_StatBase"));
    statPayload.Append(MakeTes4SubStr("FULL", "M37 Stat"));
    statPayload.Append(MakeTes4SubStr("MODL", modelPath));
    const uint32_t statFlags = statQuirkFlag ? 0x00040000u : 0u; // Oblivion sets this without zlib
    Bytes statGroup;
    statGroup.Append(MakeTes4Record(spec, "STAT", kM37StatFormId, statFlags, statPayload));
    out.Append(MakeTes4Grup(spec, LabelTag("STAT"), 0, statGroup));

    Bytes wrldPayload;
    wrldPayload.Append(MakeTes4SubStr("EDID", "M37World"));
    Bytes dnam;
    dnam.F32(-10000.0f);
    dnam.F32(-10000.0f);
    wrldPayload.Append(MakeTes4Sub("DNAM", dnam));

    Bytes cellPayload;
    cellPayload.Append(MakeTes4SubStr("EDID", cellEditorId));
    cellPayload.Append(MakeTes4SubStr("FULL", "M37 Exterior Cell"));
    cellPayload.Append(MakeTes4SubU8("DATA", 0));
    Bytes xclc;
    xclc.I32(0);
    xclc.I32(0);
    xclc.U32(0);
    cellPayload.Append(MakeTes4Sub("XCLC", xclc));
    const Bytes cellRecord = MakeTes4Record(spec, "CELL", kM37CellFormId, 0, cellPayload);

    Bytes landPayload;
    landPayload.Append(MakeTes4SubU32("DATA", 4));
    AppendVhgtFlat33(landPayload, 10.0f); // 10 * 8 = 80 game units high
    const Bytes landRecord = MakeTes4Record(spec, "LAND", kM37LandFormId, 0, landPayload);

    Bytes refPayload;
    refPayload.Append(MakeTes4SubStr("EDID", "M37_StatRef"));
    refPayload.Append(MakeTes4SubU32("NAME", kM37StatFormId));
    Bytes refData;
    refData.F32(2048.0f);
    refData.F32(2048.0f);
    refData.F32(80.0f);
    refData.F32(0.0f);
    refData.F32(0.0f);
    refData.F32(0.0f);
    refPayload.Append(MakeTes4Sub("DATA", refData));
    const Bytes refRecord = MakeTes4Record(spec, "REFR", kM37RefFormId, 0, refPayload);

    Bytes cellContent;
    cellContent.Append(landRecord);
    cellContent.Append(refRecord);
    const Bytes group9 = MakeTes4Grup(spec, LabelId(kM37CellFormId), 9, cellContent);
    const Bytes group6 = MakeTes4Grup(spec, LabelId(kM37CellFormId), 6, group9);
    Bytes subblockChildren;
    subblockChildren.Append(cellRecord);
    subblockChildren.Append(group6);
    const Bytes extSubblock = MakeTes4Grup(spec, LabelXY(0, 0), 5, subblockChildren);
    const Bytes extBlock = MakeTes4Grup(spec, LabelXY(0, 0), 4, extSubblock);
    Bytes worldChildren;
    worldChildren.Append(MakeTes4Record(spec, "WRLD", kM37WorldspaceFormId, 0, wrldPayload));
    worldChildren.Append(MakeTes4Grup(spec, LabelId(kM37WorldspaceFormId), 1, extBlock));
    out.Append(MakeTes4Grup(spec, LabelTag("WRLD"), 0, worldChildren));
    return out.b;
}

std::vector<uint8_t> BuildSyntheticHeaderOnlyPlugin(const EsmHeaderSpec &spec)
{
    return MakeTes4Record(spec, "TES4", 0, 0, MakeTes4HeaderPayload(spec)).b;
}

// ---- ESM format detection / GameWorld tests ----------------------------------

void TestEsmFormatDetection(const std::filesystem::path &tempDir)
{
    struct FormatCase {
        const char *name;
        EsmHeaderSpec spec;
        EsmPlugin::Format expected;
        bool quirkFlag;
    };
    const FormatCase cases[] = {
        {"Oblivion 1.0 20-byte", {20, 1.0f, 0}, EsmPlugin::Oblivion, true},
        {"Oblivion 0.8 20-byte", {20, 0.8f, 0}, EsmPlugin::Oblivion, false},
        {"FO3 0.94 24-byte", {24, 0.94f, 15}, EsmPlugin::Fallout3, false},
        {"FNV 1.32 24-byte", {24, 1.32f, 15}, EsmPlugin::FalloutNewVegas, false},
        {"Skyrim LE 1.70 v43", {24, 1.70f, 43}, EsmPlugin::SkyrimLE, false},
        {"Skyrim LE 0.94 v43", {24, 0.94f, 43}, EsmPlugin::SkyrimLE, false},
        {"Skyrim SE 1.70 v44", {24, 1.70f, 44}, EsmPlugin::SkyrimSE, false},
    };
    int caseIndex = 0;
    for (const FormatCase &item : cases) {
        const std::string cellEditorId = std::string("M37Fmt_") + item.name + "_" + std::to_string(caseIndex);
        const std::vector<uint8_t> bytes =
            BuildSyntheticWorldPlugin(item.spec, cellEditorId, "meshes/m37/stat.nif", item.quirkFlag);
        const std::filesystem::path path = tempDir / ("m37_fmt_" + std::to_string(caseIndex) + ".esm");
        CHECK(WriteBytes(path, bytes));
        EsmPlugin mem;
        std::string error;
        const bool parsed = EsmReader::Parse(bytes.data(), bytes.size(), mem, error);
        CHECK(parsed);
        if (!parsed)
            std::fprintf(stderr, "M37 ESM format case %s error: %s\n", item.name, error.c_str());
        CHECK(mem.format == item.expected);
        CHECK(mem.recordHeaderSize == item.spec.headerSize);
        CHECK(mem.hasFormVersionField == (item.spec.headerSize == 24));
        CHECK(mem.formVersion == item.spec.formVersion);
        CHECK_NEAR(mem.hedrVersion, item.spec.hedrVersion, 1e-4);
        CHECK(EsmPlugin::IsTes4Family(mem.format));
        CHECK(mem.cells.size() == 1u);
        CHECK(mem.inlineLands.size() == 1u);
        CHECK(CellUnitsForEsm(mem) == 4096.0f);
        EsmLandData land;
        error.clear();
        const bool landOk = EsmReader::LoadLand(mem, kM37WorldspaceFormId, 0, 0, land, &error);
        CHECK(landOk);
        if (landOk) {
            CHECK(land.tes4 && land.gridSize == 33);
            CHECK(land.heights.size() == 33u * 33u);
            CHECK(land.hasHeights);
            CHECK_NEAR(land.heights[16u + 16u * 33u], 80.0f, 1e-3);
        }
        const EsmCell *cell = mem.FindCell(cellEditorId);
        CHECK(cell != nullptr);
        if (cell != nullptr) {
            CHECK(!cell->IsInterior());
            CHECK(cell->gridX == 0 && cell->gridY == 0);
            CHECK(cell->worldspaceFormId == kM37WorldspaceFormId);
            CHECK(cell->refs.size() == 1u);
        }

        EsmPlugin disk;
        error.clear();
        const bool loaded = EsmReader::LoadFile(path.u8string(), disk, error);
        CHECK(loaded);
        if (!loaded)
            std::fprintf(stderr, "M37 ESM disk case %s error: %s\n", item.name, error.c_str());
        CHECK(disk.format == item.expected);
        CHECK(disk.recordHeaderSize == item.spec.headerSize);
        CHECK(disk.formVersion == item.spec.formVersion);
        CHECK_NEAR(disk.hedrVersion, item.spec.hedrVersion, 1e-4);
        CHECK(disk.cells.size() == 1u);
        CHECK(disk.lands.size() == 1u);
        if (item.quirkFlag) {
            // Oblivion's 0x40000 flag without a zlib stream must not break parse.
            const EsmObject *stat = disk.FindObject(kM37StatFormId);
            CHECK(stat != nullptr && stat->editorId == "M37_StatBase");
        }
        ++caseIndex;
    }
    std::printf("M37 ESM format detection: Oblivion(20B) FO3/FNV/SkyrimLE/SE(24B) 33x33 LAND cell=4096 quirk=ok\n");
}

void TestGameWorldMidEra(const std::filesystem::path &tempDir, bool oblivion)
{
    const std::string stem = oblivion ? "oblivion" : "fo3";
    const std::filesystem::path root = tempDir / ("m37_world_" + stem);
    const std::filesystem::path dataDir = root / "Data";
    const std::filesystem::path cellEditorId = oblivion ? "M37_OblivionExtCell" : "M37_Fo3ExtCell";
    const std::string modelPath = "meshes/m37/stat.nif";
    std::error_code ec;
    std::filesystem::create_directories(dataDir, ec);

    const Bytes nif = oblivion ? MakeOblivionNif20005() : MakeFo3Nif20207();
    if (oblivion) {
        const std::vector<BsaSpec> specs = {
            {"meshes\\m37", "stat.nif", nif.b, true},
        };
        const std::vector<uint8_t> archive = BuildBsa103(0u, specs);
        CHECK(WriteBytes(dataDir / "Oblivion - Meshes.bsa", archive));
    } else {
        CHECK(WriteBytes(dataDir / "meshes" / "m37" / "stat.nif", nif.b));
    }

    EsmHeaderSpec spec;
    spec.headerSize = oblivion ? 20 : 24;
    spec.hedrVersion = oblivion ? 1.0f : 0.94f;
    spec.formVersion = oblivion ? 0 : 15;
    const std::vector<uint8_t> pluginBytes =
        BuildSyntheticWorldPlugin(spec, cellEditorId.u8string(), modelPath, oblivion);
    const std::filesystem::path pluginPath = root / (oblivion ? "M37_Oblivion.esm" : "M37_Fallout3.esm");
    CHECK(WriteBytes(pluginPath, pluginBytes));

    const EsmPlugin::Format expectedFormat = oblivion ? EsmPlugin::Oblivion : EsmPlugin::Fallout3;
    const uint32_t expectedBsVersion = oblivion ? 11u : 34u;
    const size_t expectedVertices = oblivion ? 8u : 4u;

    {
        GameWorld world;
        std::string error;
        GameWorldLoadOptions options;
        options.dataDirOverride = dataDir.u8string();
        options.lodRadius = 0;
        const bool loaded = LoadGameWorld(pluginPath.u8string(), world, error, cellEditorId.u8string(),
                                          std::numeric_limits<int32_t>::min(),
                                          std::numeric_limits<int32_t>::min(), nullptr, &options);
        CHECK(loaded);
        if (!loaded)
            std::fprintf(stderr, "M37 %s world load error: %s\n", stem.c_str(), error.c_str());
        CHECK(world.esm.format == expectedFormat);
        CHECK(world.esm.recordHeaderSize == spec.headerSize);
        CHECK(world.esm.formVersion == spec.formVersion);
        CHECK(world.cell.exterior);
        CHECK(world.cell.gridX == 0 && world.cell.gridY == 0);
        CHECK(world.cell.editorId == cellEditorId.u8string());
        CHECK(CellUnitsForEsm(world.esm) == 4096.0f);
        CHECK(world.esmRefCount >= 1u);
        CHECK(world.resolvedRefCount >= 1u);
        CHECK(world.cell.instances.size() >= 2u); // terrain + placed STAT
        CHECK(world.staticBodies >= 2u);
        bool sawStat = false;
        bool sawTerrain = false;
        for (const GameInstance &inst : world.cell.instances) {
            if (inst.isTerrain)
                sawTerrain = true;
            if (inst.baseType == "STAT" && inst.refEditorId == "M37_StatRef")
                sawStat = true;
        }
        CHECK(sawTerrain && sawStat);

        const GameModel *model = nullptr;
        for (const GameModel &m : world.models) {
            if (m.relativePath == modelPath)
                model = &m;
        }
        CHECK(model != nullptr);
        if (model != nullptr) {
            CHECK(model->nif.bsVersion == expectedBsVersion);
            CHECK(model->nif.vertexCount == expectedVertices);
            CHECK(!model->nif.shapes.empty());
            if (!model->nif.shapes.empty())
                CHECK(model->nif.shapes[0].diffuseTexture.find(".dds") != std::string::npos);
        }

        // 33x33 terrain heightmap (80 game units = 0.8 m) drives the spawn.
        EsmLandData land;
        error.clear();
        CHECK(EsmReader::LoadLand(world.esm, kM37WorldspaceFormId, 0, 0, land, &error));
        CHECK(land.gridSize == 33 && land.heights.size() == 1089u);
        CHECK_NEAR(land.heights[16u + 16u * 33u], 80.0f, 1e-3);

        error.clear();
        const bool verified = VerifyCellPlayer(world, error);
        CHECK(verified);
        if (!verified)
            std::fprintf(stderr, "M37 %s VerifyCellPlayer error: %s\n", stem.c_str(), error.c_str());
        const CharacterState st = world.physics.GetCharacterState(world.player);
        CHECK(st.onGround);
        CHECK_NEAR(st.position.y, 0.8f, 0.25f);
        // Exterior cell (0,0) center = (2048, 2048) game units = (20.48, -20.48) m.
        CHECK_NEAR(st.position.x, 20.48f, 0.5f);
        CHECK_NEAR(st.position.z, -20.48f, 0.5f);
    }
    CHECK(PhysicsWorld::LeakedBodyCount() == 0u);

    if (oblivion) {
        std::printf("M37 GameWorld Oblivion: format=Oblivion header=20 land=33x33(80u) bsa=v103 nif=20.0.0.5/"
                    "bs11 refs=%s grounded=ok leaked=0\n",
                    "ok");
    } else {
        std::printf("M37 GameWorld FO3: format=Fallout3 header=24 land=33x33(80u) nif=20.2.0.7/bs34 "
                    "refs=ok grounded=ok leaked=0\n");
    }
}

// ---- Process helper + OwnershipGuard exit 2 ----------------------------------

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
        ("openck_m37_proc_" + std::to_string(GetCurrentProcessId()) + "_" + std::to_string(serial) + ".log");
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
    si.hStdInput = nullptr;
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

void TestOwnershipExit2(const std::filesystem::path &tempDir, const std::filesystem::path &engineExe)
{
    std::error_code ec;
    if (!std::filesystem::is_regular_file(engineExe, ec)) {
        std::printf("M37 OwnershipGuard exit2: skipped (openck_engine.exe not found at '%s')\n",
                    engineExe.u8string().c_str());
        return;
    }
    struct Reserved {
        const char *fileName;
        EsmHeaderSpec spec;
        const char *requiredGame;
    };
    const Reserved cases[] = {
        {"Oblivion.esm", {20, 1.0f, 0}, "Oblivion"},
        {"Fallout3.esm", {24, 0.94f, 15}, "Fallout3"},
        {"FalloutNV.esm", {24, 1.32f, 15}, "FalloutNewVegas"},
    };
    int checked = 0;
    int skipped = 0;
    for (const Reserved &item : cases) {
        const std::filesystem::path fakePath = tempDir / item.fileName;
        CHECK(WriteBytes(fakePath, BuildSyntheticHeaderOnlyPlugin(item.spec)));
        const OwnershipResult result = OwnershipGuard::VerifyExecutionAllowed(fakePath.u8string());
        CHECK(result.retailRequired);
        if (result.allowed) {
            std::printf("M37 OwnershipGuard %s: licensed install detected; unowned exit2 check skipped\n",
                        item.fileName);
            ++skipped;
            continue;
        }
        CHECK(!result.allowed);
        CHECK(result.requiredGame == item.requiredGame);
        const std::string command = "\"" + engineExe.u8string() + "\" --headless-load \"" + fakePath.u8string() + "\"";
        std::string output;
        int exitCode = -1;
        CHECK(RunCommandCapture(command, output, exitCode));
        CHECK(exitCode == 2);
        CHECK(output.find("Ownership verification failed") != std::string::npos);
        if (exitCode != 2)
            std::fprintf(stderr, "M37 ownership check %s exit=%d output=%s\n", item.fileName, exitCode,
                         output.c_str());
        ++checked;
    }
    std::printf("M37 OwnershipGuard: unowned reserved masters exit=2 checked=%d skipped=%d\n", checked, skipped);
}

} // namespace

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::error_code ec;
    const std::filesystem::path tempDir =
        std::filesystem::temp_directory_path(ec) /
        ("openck_m37_test_" + std::to_string(
#ifdef _WIN32
                                 static_cast<unsigned long>(GetCurrentProcessId())
#else
                                 0ul
#endif
                                 ));
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    const std::filesystem::path selfDir =
        argc > 0 ? std::filesystem::absolute(std::filesystem::u8path(argv[0])).parent_path()
                 : std::filesystem::current_path();

    TestBsaV103(tempDir);
    TestOblivionNif(tempDir);
    TestFo3Nif(tempDir);
    TestEsmFormatDetection(tempDir);

    PhysicsWorld::InitializeJolt();
    TestGameWorldMidEra(tempDir, true);
    TestGameWorldMidEra(tempDir, false);
    CHECK(PhysicsWorld::LeakedBodyCount() == 0u);
    PhysicsWorld::ShutdownJolt();

    TestOwnershipExit2(tempDir, selfDir / "openck_engine.exe");

    std::filesystem::remove_all(tempDir, ec);
    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
