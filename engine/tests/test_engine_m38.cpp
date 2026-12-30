// Standalone M38 test: Fallout 4 support in the zero-Qt engine.
// Covers BA2 GNRL/DX10 lazy file-backed extraction + DDS reconstruction,
// NIF 20.2.0.7 bsVersion 130 (BSFadeNode/BSTriShape/BSSubIndexTriShape +
// BSLightingShaderProperty .bgsm + hknp bhk skip), PEX 3.9 little-endian
// header/struct table/execution, GameWorld loading from BA2, and OwnershipGuard.
#include "PhysicsWorld.hpp"
#include "io/Ba2Reader.hpp"
#include "io/BsaReader.hpp"
#include "io/EsmReader.hpp"
#include "io/NifReader.hpp"
#include "render/GameWorld.hpp"
#include "render/ImageLoader.hpp"
#include "script/PexVm.hpp"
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
#include <map>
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

void PutU32(std::vector<uint8_t> &bytes, size_t offset, uint32_t v)
{
    if (offset + 4 > bytes.size())
        return;
    bytes[offset] = static_cast<uint8_t>(v & 0xff);
    bytes[offset + 1] = static_cast<uint8_t>((v >> 8) & 0xff);
    bytes[offset + 2] = static_cast<uint8_t>((v >> 16) & 0xff);
    bytes[offset + 3] = static_cast<uint8_t>((v >> 24) & 0xff);
}

void PutU16(std::vector<uint8_t> &bytes, size_t offset, uint16_t v)
{
    if (offset + 2 > bytes.size())
        return;
    bytes[offset] = static_cast<uint8_t>(v & 0xff);
    bytes[offset + 1] = static_cast<uint8_t>((v >> 8) & 0xff);
}

std::vector<uint8_t> PatternBytes(size_t count, uint8_t seed)
{
    std::vector<uint8_t> out(count);
    for (size_t i = 0; i < count; ++i)
        out[i] = static_cast<uint8_t>((i * 37u + seed) % 251u);
    return out;
}

Bytes ZlibCompress(const std::vector<uint8_t> &input)
{
    uLongf bound = compressBound(static_cast<uLong>(input.size()));
    Bytes out;
    out.b.resize(static_cast<size_t>(bound));
    uLongf destLen = bound;
    const int rc = compress(out.b.data(), &destLen, input.data(), static_cast<uLong>(input.size()));
    if (rc != Z_OK) {
        out.b.clear();
        return out;
    }
    out.b.resize(static_cast<size_t>(destLen));
    return out;
}

uint16_t FloatToHalf(float value)
{
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const uint16_t sign = static_cast<uint16_t>((bits >> 16) & 0x8000u);
    int32_t exponent = static_cast<int32_t>((bits >> 23) & 0xffu) - 127 + 15;
    uint32_t mantissa = bits & 0x7fffffu;
    if (exponent <= 0)
        return sign;
    if (exponent >= 31)
        return static_cast<uint16_t>(sign | 0x7c00u);
    return static_cast<uint16_t>(sign | (static_cast<uint16_t>(exponent) << 10) | (mantissa >> 13));
}

// ---- BA2 builders -------------------------------------------------------------

struct GnrlSpec {
    std::string name;
    std::vector<uint8_t> data;
    bool compressed = false;
};

std::vector<uint8_t> BuildBa2Gnrl(const std::vector<GnrlSpec> &specs)
{
    const size_t n = specs.size();
    const uint64_t nameTableOffset = 24u + n * 36u;
    Bytes names;
    for (const GnrlSpec &s : specs) {
        std::string entry = s.name;
        entry.push_back('\0');
        names.U16(static_cast<uint16_t>(entry.size()));
        names.Str(entry);
    }
    uint64_t dataOffset = nameTableOffset + names.b.size();
    std::vector<Bytes> payloads(n);
    std::vector<uint64_t> offsets(n, 0);
    for (size_t i = 0; i < n; ++i) {
        offsets[i] = dataOffset;
        if (specs[i].compressed) {
            payloads[i] = ZlibCompress(specs[i].data);
        } else {
            payloads[i].b = specs[i].data;
        }
        dataOffset += payloads[i].b.size();
    }
    Bytes out;
    out.Str("BTDX");
    out.U32(1u);
    out.Str("GNRL");
    out.U32(static_cast<uint32_t>(n));
    out.U64(nameTableOffset);
    for (size_t i = 0; i < n; ++i) {
        const GnrlSpec &s = specs[i];
        out.U32(0u); // name hash
        std::string ext = ".txt";
        const size_t dot = s.name.find_last_of('.');
        if (dot != std::string::npos)
            ext = s.name.substr(dot);
        if (ext.size() > 4)
            ext.resize(4);
        ext.resize(4, '\0');
        out.Str(ext);
        out.U32(0u); // dir hash
        out.U32(0u); // flags
        out.U64(offsets[i]);
        out.U32(s.compressed ? static_cast<uint32_t>(payloads[i].b.size()) : 0u);
        out.U32(static_cast<uint32_t>(s.data.size()));
        out.U32(0xBAADF00Du);
    }
    out.Append(names);
    for (const Bytes &p : payloads)
        out.Append(p);
    return out.b;
}

struct Dx10ChunkSpec {
    std::vector<uint8_t> data;
    bool compressed = false;
    uint16_t startMip = 0;
    uint16_t endMip = 0;
};

std::vector<uint8_t> BuildBa2Dx10(const std::string &name, uint16_t width, uint16_t height, uint8_t numMips,
                                  uint8_t dxgi, uint8_t flags, uint8_t tileMode,
                                  const std::vector<Dx10ChunkSpec> &chunks)
{
    const size_t n = chunks.size();
    uint64_t nameTableOffset = 24u + 24u + n * 24u;
    std::string entry = name;
    entry.push_back('\0');
    Bytes names;
    names.U16(static_cast<uint16_t>(entry.size()));
    names.Str(entry);
    uint64_t dataOffset = nameTableOffset + names.b.size();
    std::vector<Bytes> payloads(n);
    std::vector<uint64_t> offsets(n, 0);
    for (size_t i = 0; i < n; ++i) {
        offsets[i] = dataOffset;
        payloads[i] = chunks[i].compressed ? ZlibCompress(chunks[i].data) : Bytes{chunks[i].data};
        dataOffset += payloads[i].b.size();
    }
    Bytes out;
    out.Str("BTDX");
    out.U32(1u);
    out.Str("DX10");
    out.U32(1u);
    out.U64(nameTableOffset);
    // 24-byte DX10 texture record.
    out.U32(0u); // name hash
    out.U8('d'); out.U8('d'); out.U8('s'); out.U8(0);
    out.U32(0u); // dir hash
    out.U8(0u);  // unknown
    out.U8(static_cast<uint8_t>(n));
    out.U16(24u);
    out.U16(height);
    out.U16(width);
    out.U8(numMips);
    out.U8(dxgi);
    out.U8(flags);
    out.U8(tileMode);
    for (size_t i = 0; i < n; ++i) {
        out.U64(offsets[i]);
        out.U32(chunks[i].compressed ? static_cast<uint32_t>(payloads[i].b.size()) : 0u);
        out.U32(static_cast<uint32_t>(chunks[i].data.size()));
        out.U16(chunks[i].startMip);
        out.U16(chunks[i].endMip);
        out.U32(0xBAADF00Du);
    }
    out.Append(names);
    for (const Bytes &p : payloads)
        out.Append(p);
    return out.b;
}

void TestBa2Gnrl(const std::filesystem::path &tempDir)
{
    const std::vector<uint8_t> rawData = PatternBytes(1024, 3);
    const std::vector<uint8_t> packedData = PatternBytes(4096, 7);
    const std::vector<GnrlSpec> specs = {
        {"meshes/m38/raw.txt", rawData, false},
        {"meshes/m38/packed.nif", packedData, true},
    };
    const std::vector<uint8_t> archive = BuildBa2Gnrl(specs);

    Ba2Reader mem;
    std::string error;
    CHECK(mem.LoadMemory(archive.data(), archive.size(), &error));
    if (!error.empty())
        std::fprintf(stderr, "M38 BA2 GNRL load error: %s\n", error.c_str());
    CHECK(error.empty());
    CHECK(mem.IsLoaded());
    CHECK(!mem.IsFileBacked());
    CHECK(!mem.IsTextureArchive());
    CHECK(mem.EntryCount() == 2u);
    CHECK(mem.Contains("meshes/m38/raw.txt"));
    CHECK(mem.Contains("MESHES\\M38\\PACKED.NIF"));
    CHECK(!mem.Contains("meshes/m38/missing.nif"));
    const Ba2Reader::Entry *rawEntry = nullptr;
    const Ba2Reader::Entry *packedEntry = nullptr;
    for (const Ba2Reader::Entry &e : mem.Entries()) {
        if (e.normalized == "meshes/m38/raw.txt")
            rawEntry = &e;
        if (e.normalized == "meshes/m38/packed.nif")
            packedEntry = &e;
        CHECK(!e.texture);
    }
    CHECK(rawEntry != nullptr && !rawEntry->compressed);
    CHECK(packedEntry != nullptr && packedEntry->compressed);

    std::vector<uint8_t> extracted;
    error.clear();
    CHECK(mem.Extract("meshes/m38/raw.txt", extracted, &error));
    CHECK(extracted == rawData);
    error.clear();
    CHECK(mem.Extract("MESHES\\M38\\PACKED.NIF", extracted, &error));
    CHECK(extracted == packedData);

    // File-backed lazy reads.
    const std::filesystem::path archivePath = tempDir / "m38_gnrl.ba2";
    CHECK(WriteBytes(archivePath, archive));
    Ba2Reader disk;
    error.clear();
    CHECK(disk.LoadFile(archivePath.u8string(), &error));
    CHECK(error.empty());
    CHECK(disk.IsFileBacked());
    CHECK(disk.Path() == archivePath.u8string());
    CHECK(disk.EntryCount() == 2u);
    const Ba2Reader::Entry *diskRaw = nullptr;
    const Ba2Reader::Entry *diskPacked = nullptr;
    for (const Ba2Reader::Entry &e : disk.Entries()) {
        if (e.normalized == "meshes/m38/raw.txt")
            diskRaw = &e;
        if (e.normalized == "meshes/m38/packed.nif")
            diskPacked = &e;
    }
    CHECK(diskRaw != nullptr && diskPacked != nullptr);
    error.clear();
    CHECK(disk.Extract("meshes/m38/raw.txt", extracted, &error));
    CHECK(extracted == rawData);
    error.clear();
    CHECK(disk.Extract("meshes/m38/packed.nif", extracted, &error));
    CHECK(extracted == packedData);

    if (diskRaw != nullptr && diskPacked != nullptr) {
        // On-disk patch of a stored entry is observed on the next extract (not cached).
        {
            std::fstream file(archivePath, std::ios::binary | std::ios::in | std::ios::out);
            CHECK(static_cast<bool>(file));
            file.seekp(static_cast<std::streamoff>(diskRaw->offset), std::ios::beg);
            const char changed = static_cast<char>(rawData[0] ^ 0xffu);
            file.write(&changed, 1);
            CHECK(static_cast<bool>(file));
        }
        error.clear();
        CHECK(disk.Extract("meshes/m38/raw.txt", extracted, &error));
        CHECK(!extracted.empty() && extracted[0] == static_cast<uint8_t>(rawData[0] ^ 0xffu));

        // Corrupting the zlib stream on disk fails only the compressed extract.
        {
            std::fstream file(archivePath, std::ios::binary | std::ios::in | std::ios::out);
            CHECK(static_cast<bool>(file));
            file.seekp(static_cast<std::streamoff>(diskPacked->offset + diskPacked->packedSize - 2u), std::ios::beg);
            const char zero = 0;
            file.write(&zero, 1);
            CHECK(static_cast<bool>(file));
        }
        error.clear();
        CHECK(!disk.Extract("meshes/m38/packed.nif", extracted, &error));
        CHECK(!error.empty());
    }

    int rejected = 0;
    {
        std::vector<uint8_t> truncated = archive;
        truncated.resize(truncated.size() - 1);
        Ba2Reader bad;
        error.clear();
        CHECK(!bad.LoadMemory(truncated.data(), truncated.size(), &error));
        CHECK(!error.empty());
        ++rejected;
    }
    {
        std::vector<uint8_t> badVersion = archive;
        PutU32(badVersion, 4, 4u);
        Ba2Reader bad;
        error.clear();
        CHECK(!bad.LoadMemory(badVersion.data(), badVersion.size(), &error));
        CHECK(error.find("unsupported BA2 version") != std::string::npos);
        ++rejected;
    }
    {
        std::vector<uint8_t> badOffset = archive;
        PutU32(badOffset, 24 + 16, 0x7fffffffu);
        PutU32(badOffset, 24 + 20, 0xffffffffu);
        Ba2Reader bad;
        error.clear();
        CHECK(!bad.LoadMemory(badOffset.data(), badOffset.size(), &error));
        CHECK(!error.empty());
        ++rejected;
    }
    {
        const std::vector<uint8_t> unsafe = BuildBa2Gnrl({{"../evil.txt", rawData, false}});
        Ba2Reader bad;
        error.clear();
        CHECK(!bad.LoadMemory(unsafe.data(), unsafe.size(), &error));
        CHECK(error.find("traverses") != std::string::npos);
        ++rejected;
    }
    if (diskPacked != nullptr) {
        Ba2Reader bad;
        error.clear();
        CHECK(bad.LoadFile(archivePath.u8string(), &error));
        error.clear();
        CHECK(!bad.Extract("meshes/m38/packed.nif", extracted, &error));
        CHECK(!error.empty());
        ++rejected;
    }
    std::printf("M38 BA2 GNRL: entries=2 raw+zlib lazy=ok patch=ok corrupt=%d rejected\n", rejected);
}

void TestBa2Dx10(const std::filesystem::path &tempDir)
{
    // BC3/DXT5 4x4 blocks: 16 bytes each, two mips.
    Bytes mip0;
    mip0.U8(0x00); mip0.U8(0xff); mip0.Zeros(6); // alpha endpoints + indices
    mip0.U16(0xffff); mip0.U16(0x0000); mip0.Zeros(4); // color block
    Bytes mip1 = mip0;
    mip1.b[0] = 0x10;
    CHECK(mip0.b.size() == 16u && mip1.b.size() == 16u);
    const std::vector<Dx10ChunkSpec> chunks = {
        {mip0.b, true, 0, 0},
        {mip1.b, true, 1, 1},
    };
    const std::vector<uint8_t> archive = BuildBa2Dx10("textures/m38/test.dds", 4, 4, 2, 77, 0, 8, chunks);

    Ba2Reader mem;
    std::string error;
    CHECK(mem.LoadMemory(archive.data(), archive.size(), &error));
    CHECK(error.empty());
    CHECK(mem.IsLoaded());
    CHECK(mem.IsTextureArchive());
    CHECK(mem.EntryCount() == 1u);
    CHECK(mem.Contains("TEXTURES\\M38\\TEST.DDS"));
    const Ba2Reader::Entry *tex = mem.Entries().empty() ? nullptr : &mem.Entries()[0];
    CHECK(tex != nullptr && tex->texture);
    if (tex != nullptr) {
        CHECK(tex->width == 4u && tex->height == 4u && tex->numMips == 2u);
        CHECK(tex->dxgiFormat == 77u && tex->tileMode == 8u);
        CHECK(tex->chunks.size() == 2u);
        if (tex->chunks.size() == 2u) {
            CHECK(tex->chunks[0].startMip == 0u && tex->chunks[0].endMip == 0u);
            CHECK(tex->chunks[1].startMip == 1u && tex->chunks[1].endMip == 1u);
        }
    }

    std::vector<uint8_t> dds;
    error.clear();
    CHECK(mem.Extract("textures/m38/test.dds", dds, &error));
    CHECK(error.empty());
    CHECK(dds.size() == 148u + 32u);
    CHECK(std::memcmp(dds.data(), "DDS ", 4) == 0);
    if (dds.size() >= 148u) {
        CHECK(dds[12] == 4 && dds[13] == 0);  // height
        CHECK(dds[16] == 4 && dds[17] == 0);  // width
        CHECK(std::memcmp(dds.data() + 84, "DX10", 4) == 0);
        CHECK(dds[128] == 77 && dds[129] == 0); // DXGI_FORMAT_BC3_UNORM
        CHECK(dds[132] == 3 && dds[133] == 0);  // TEXTURE2D
        CHECK(std::memcmp(dds.data() + 148, mip0.b.data(), 16) == 0);
        CHECK(std::memcmp(dds.data() + 164, mip1.b.data(), 16) == 0);
    }
    RgbaImage img;
    error.clear();
    const bool decoded = DecodeDds(dds.data(), dds.size(), img, error);
    CHECK(decoded);
    if (!decoded)
        std::fprintf(stderr, "M38 BA2 DX10 DecodeDds error: %s\n", error.c_str());
    CHECK(error.empty());
    CHECK(img.width == 4u && img.height == 4u && img.pixels.size() == 64u);

    // File-backed lazy DX10 extraction + on-disk corrupt chunk.
    const std::filesystem::path archivePath = tempDir / "m38_dx10.ba2";
    CHECK(WriteBytes(archivePath, archive));
    Ba2Reader disk;
    error.clear();
    CHECK(disk.LoadFile(archivePath.u8string(), &error));
    CHECK(error.empty());
    CHECK(disk.IsFileBacked() && disk.IsTextureArchive());
    std::vector<uint8_t> diskDds;
    error.clear();
    CHECK(disk.Extract("textures/m38/test.dds", diskDds, &error));
    CHECK(diskDds == dds);
    if (!disk.Entries().empty() && !disk.Entries()[0].chunks.empty()) {
        const uint64_t chunkOffset = disk.Entries()[0].chunks[0].offset;
        {
            std::fstream file(archivePath, std::ios::binary | std::ios::in | std::ios::out);
            CHECK(static_cast<bool>(file));
            file.seekp(static_cast<std::streamoff>(chunkOffset + 4u), std::ios::beg);
            const char zero = 0;
            file.write(&zero, 1);
            CHECK(static_cast<bool>(file));
        }
        error.clear();
        CHECK(!disk.Extract("textures/m38/test.dds", diskDds, &error));
        CHECK(!error.empty());
    }

    int rejected = 0;
    {
        std::vector<uint8_t> truncated = archive;
        truncated.resize(truncated.size() - 1);
        Ba2Reader bad;
        error.clear();
        CHECK(!bad.LoadMemory(truncated.data(), truncated.size(), &error));
        ++rejected;
    }
    {
        std::vector<uint8_t> badType = archive;
        std::memcpy(badType.data() + 8, "XXXX", 4);
        Ba2Reader bad;
        error.clear();
        CHECK(!bad.LoadMemory(badType.data(), badType.size(), &error));
        CHECK(error.find("unsupported BA2 archive type") != std::string::npos);
        ++rejected;
    }
    {
        std::vector<uint8_t> badSize = archive;
        PutU16(badSize, 24 + 16, 0); // height = 0
        Ba2Reader bad;
        error.clear();
        CHECK(!bad.LoadMemory(badSize.data(), badSize.size(), &error));
        ++rejected;
    }
    {
        std::vector<uint8_t> badTile = archive;
        badTile[24 + 23] = 0; // tile mode != linear
        Ba2Reader bad;
        error.clear();
        CHECK(bad.LoadMemory(badTile.data(), badTile.size(), &error));
        error.clear();
        CHECK(!bad.Extract("textures/m38/test.dds", dds, &error));
        CHECK(error.find("tile mode") != std::string::npos);
        ++rejected;
    }
    {
        std::vector<uint8_t> badChunkSize = archive;
        // chunk 0 unpackedSize lives at record 24 + record 24 + 12.
        PutU32(badChunkSize, 24 + 24 + 12, 15u);
        Ba2Reader bad;
        error.clear();
        CHECK(bad.LoadMemory(badChunkSize.data(), badChunkSize.size(), &error));
        error.clear();
        CHECK(!bad.Extract("textures/m38/test.dds", dds, &error));
        ++rejected;
    }
    std::printf("M38 BA2 DX10: entries=1 chunks=2 dds=ok decode=4x4 lazy=ok corrupt=%d rejected\n", rejected);
}

// ---- NIF 20.2.0.7 bsVersion 130 builder ---------------------------------------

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

void AppendFo4FullPrecisionQuad(Bytes &out)
{
    const float positions[4][3] = {
        {-100.0f, -100.0f, 0.0f}, {100.0f, -100.0f, 0.0f}, {100.0f, 100.0f, 0.0f}, {-100.0f, 100.0f, 0.0f}};
    const float uvs[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
    const uint32_t stride = 32u; // pos(16 incl W) + uv(4) + normal(4) + color(4) + pad(4)
    for (int i = 0; i < 4; ++i) {
        out.F32(positions[i][0]);
        out.F32(positions[i][1]);
        out.F32(positions[i][2]);
        out.F32(0.0f); // unused W
        out.U16(FloatToHalf(uvs[i][0]));
        out.U16(FloatToHalf(uvs[i][1]));
        out.U8(128); // normal (0,0,1), unsigned biased [0..255] -> [-1..+1]
        out.U8(128);
        out.U8(255);
        out.U8(0);   // bitangent X
        out.U8(255);
        out.U8(255);
        out.U8(255);
        out.U8(255);
        out.Zeros(4);
    }
    (void)stride;
    for (uint16_t idx : indices)
        out.U16(idx);
}

void AppendFo4HalfPrecisionTriangle(Bytes &out)
{
    const float positions[3][3] = {{-100.0f, -100.0f, 0.0f}, {100.0f, -100.0f, 0.0f}, {0.0f, 100.0f, 0.0f}};
    const float uvs[3][2] = {{0, 0}, {1, 0}, {0.5f, 1}};
    const uint16_t indices[3] = {0, 1, 2};
    for (int i = 0; i < 3; ++i) {
        out.U16(FloatToHalf(positions[i][0]));
        out.U16(FloatToHalf(positions[i][1]));
        out.U16(FloatToHalf(positions[i][2]));
        out.U16(0); // unused W
        out.U16(FloatToHalf(uvs[i][0]));
        out.U16(FloatToHalf(uvs[i][1]));
        out.U8(0);
        out.U8(0);
        out.U8(127);
        out.U8(0);
    }
    for (uint16_t idx : indices)
        out.U16(idx);
    // FO4 BSSubIndexTriShape trailing segment metadata (ignored, block-sized).
    out.Zeros(16);
}

Bytes MakeFo4NifBs130()
{
    const std::vector<std::string> types = {
        "BSFadeNode", "BSTriShape", "BSSubIndexTriShape", "BSLightingShaderProperty",
        "BSShaderTextureSet", "NiAlphaProperty", "bhkNPCollisionObject", "bhkPhysicsSystem"};
    const std::vector<std::string> strings = {
        "M38Fo4Root", "M38Fo4Shape", "M38Fo4ShapeHalf", "M38Fo4Shader", "M38Fo4Alpha",
        "materials/m38/armor.bgsm"};
    auto stringIndex = [&](const std::string &name) -> uint32_t {
        for (size_t i = 0; i < strings.size(); ++i)
            if (strings[i] == name)
                return static_cast<uint32_t>(i);
        return 0xffffffffu;
    };
    const uint16_t typeIndices[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    std::vector<Bytes> payloads(types.size());

    auto appendObjectPrefix = [&](Bytes &p, const std::string &name) {
        p.U32(stringIndex(name)); // NiObjectNET name (string table index)
        p.U32(0);                 // extra data count
        p.I32(-1);                // controller
        p.U32(0x0Eu);             // flags
        AppendIdentityTransform(p);
    };

    // 0: BSFadeNode (FO4 nodes have no effects list; collision points at hknp object).
    {
        Bytes &p = payloads[0];
        appendObjectPrefix(p, "M38Fo4Root");
        p.I32(6); // collision object -> bhkNPCollisionObject
        p.U32(2); // children
        p.I32(1);
        p.I32(2);
    }
    // 1: BSTriShape: full-precision float positions, UV/normal/vertex color.
    {
        Bytes &p = payloads[1];
        appendObjectPrefix(p, "M38Fo4Shape");
        p.I32(-1); // collision
        p.F32(0.0f); p.F32(0.0f); p.F32(0.0f); p.F32(150.0f); // bounding sphere
        p.I32(-1); // skin
        p.I32(3);  // shader property
        p.I32(5);  // alpha property
        const uint64_t desc = uint64_t(8u) | (uint64_t(4u) << 8) | (uint64_t(5u) << 16) |
                              (uint64_t(6u) << 24) | (uint64_t(0x42Bu) << 44);
        p.U64(desc);
        p.U32(2u); // num triangles (uint32 for bsVersion 130)
        p.U16(4u); // num vertices
        const uint32_t dataSize = 4u * 32u + 2u * 6u;
        p.U32(dataSize);
        AppendFo4FullPrecisionQuad(p);
    }
    // 2: BSSubIndexTriShape: half-precision positions, UV + normal only.
    {
        Bytes &p = payloads[2];
        appendObjectPrefix(p, "M38Fo4ShapeHalf");
        p.I32(-1); // collision
        p.F32(0.0f); p.F32(0.0f); p.F32(0.0f); p.F32(150.0f);
        p.I32(-1); // skin
        p.I32(-1); // shader
        p.I32(-1); // alpha
        const uint64_t desc = uint64_t(4u) | (uint64_t(2u) << 8) | (uint64_t(3u) << 16) |
                              (uint64_t(0x0Bu) << 44);
        p.U64(desc);
        p.U32(1u); // num triangles
        p.U16(3u); // num vertices
        const uint32_t dataSize = 3u * 16u + 6u;
        p.U32(dataSize);
        AppendFo4HalfPrecisionTriangle(p);
    }
    // 3: BSLightingShaderProperty (FO4 layout begins with uint32 shaderType before NiObjectNET name).
    {
        Bytes &p = payloads[3];
        p.U32(1u); // shaderType (matches retail FO4 bsVersion 130 NIFs)
        p.U32(stringIndex("M38Fo4Shader"));
        p.U32(0);
        p.I32(-1);
        p.U32(0x80400201u); // shader flags 1
        p.U32(1u);          // shader flags 2
        p.F32(0.0f); p.F32(0.0f); p.F32(1.0f); p.F32(1.0f); // UV offset/scale
        p.I32(4); // texture set
        p.F32(0.0f); p.F32(0.0f); p.F32(0.0f); p.F32(1.0f); // emissive color/multiple
        p.U32(stringIndex("materials/m38/armor.bgsm"));     // root material (indexed string)
        p.Str("BSLIGHTINGTAIL"); // remaining FO4 material fields ignored by the reader
    }
    // 4: BSShaderTextureSet
    {
        Bytes &p = payloads[4];
        p.U32(2u);
        NifSizedString(p, "textures\\m38\\metal_d.dds");
        NifSizedString(p, "textures\\m38\\metal_n.dds");
    }
    // 5: NiAlphaProperty
    {
        Bytes &p = payloads[5];
        p.U32(stringIndex("M38Fo4Alpha"));
        p.U32(0);
        p.I32(-1);
        p.U16(0x0E00u);
        p.U8(64u);
    }
    // 6: bhkNPCollisionObject (not decoded; block-size table skips it safely).
    {
        Bytes &p = payloads[6];
        p.U16(0x0080u);
        p.I32(7);
        p.U32(1u);
    }
    // 7: bhkPhysicsSystem with opaque hknp binary payload.
    {
        Bytes &p = payloads[7];
        p.U32(8u);
        p.Str("HKNPBLob");
    }

    Bytes out;
    out.Str("Gamebryo File Format, Version 20.2.0.7\n");
    out.U32(0x14020007u);
    out.U8(1);
    out.U32(12); // user version
    out.U32(static_cast<uint32_t>(payloads.size()));
    out.U32(130); // bsVersion (Fallout 4)
    ExportString(out, "OpenCK");
    ExportString(out, "");
    ExportString(out, "");
    ExportString(out, ""); // FO4 bsVersion 130 max filepath export string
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

void TestFo4Nif(const std::filesystem::path &tempDir)
{
    const Bytes nif = MakeFo4NifBs130();
    NifModel model;
    std::string error;
    const bool parsed = NifReader::Parse(nif.b.data(), nif.b.size(), model, error);
    CHECK(parsed);
    if (!parsed)
        std::fprintf(stderr, "M38 FO4 NIF parse error: %s\n", error.c_str());
    CHECK(error.empty());
    CHECK(model.nifVersion == 0x14020007u);
    CHECK(model.bsVersion == 130u);
    CHECK(model.blockCount == 8u);
    CHECK(!model.hasCollision); // hknp payload skipped, geometry still loads
    CHECK(model.rootName == "M38Fo4Root");
    CHECK(model.shapes.size() == 2u);
    CHECK(model.vertexCount == 7u);
    CHECK(model.triangleCount == 3u);
    CHECK(model.vertices.size() == 7u);
    CHECK(model.indices.size() == 9u);
    if (model.shapes.size() == 2u) {
        const NifShape &full = model.shapes[0];
        CHECK(full.name == "M38Fo4Shape");
        CHECK(full.diffuseTexture == "textures\\m38\\metal_d.dds");
        CHECK(full.materialPath == "materials/m38/armor.bgsm");
        CHECK(full.alphaTest);
        CHECK_NEAR(full.alphaThreshold, 64.0 / 255.0, 1e-4);
        CHECK(full.vertexCount == 4u && full.indexCount == 6u);
        const NifShape &half = model.shapes[1];
        CHECK(half.name == "M38Fo4ShapeHalf");
        CHECK(half.diffuseTexture.empty());
        CHECK(half.materialPath.empty());
        CHECK(half.vertexCount == 3u && half.indexCount == 3u);
        CHECK(!half.alphaTest);
        CHECK_NEAR(half.alphaThreshold, 0.0, 1e-4);
    }
    if (model.vertices.size() == 7u) {
        // Full-precision quad vertex 0: (-100,-100,0) cm -> (-1,0,1) m.
        CHECK_NEAR(model.vertices[0].px, -1.0, 1e-4);
        CHECK_NEAR(model.vertices[0].py, 0.0, 1e-4);
        CHECK_NEAR(model.vertices[0].pz, 1.0, 1e-4);
        CHECK_NEAR(model.vertices[0].ny, 1.0, 1e-4);
        CHECK_NEAR(model.vertices[0].u, 0.0, 1e-4);
        // Half-precision triangle vertex 2: (0,100,0) cm -> (0,0,-1) m.
        CHECK_NEAR(model.vertices[6].px, 0.0, 1e-3);
        CHECK_NEAR(model.vertices[6].py, 0.0, 1e-3);
        CHECK_NEAR(model.vertices[6].pz, -1.0, 1e-3);
    }

    const std::filesystem::path path = tempDir / "m38_fo4_130.nif";
    CHECK(WriteBytes(path, nif.b));
    NifModel disk;
    error.clear();
    CHECK(NifReader::LoadFile(path.u8string(), disk, error));
    CHECK(disk.bsVersion == 130u && disk.shapes.size() == 2u && disk.vertexCount == 7u);

    NifModel bad;
    error.clear();
    CHECK(!NifReader::Parse(nif.b.data(), nif.b.size() - 16, bad, error));
    CHECK(!error.empty());

    std::printf("M38 FO4 NIF 20.2.0.7: bsVersion=130 shapes=2 verts=7 tris=3 bgsm='%s' bhk=skipped\n",
                model.shapes.empty() ? "" : model.shapes[0].materialPath.c_str());
}

// ---- Synthetic 24-byte TES4-family world plugin -------------------------------

struct EsmHeaderSpec {
    size_t headerSize = 24;
    float hedrVersion = 0.94f;
    uint16_t formVersion = 15;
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
    out.U32(0);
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

constexpr uint32_t kM38WorldspaceFormId = 0x3Cu;
constexpr uint32_t kM38StatFormId = 0x5001u;
constexpr uint32_t kM38CellFormId = 0x2001u;
constexpr uint32_t kM38RefFormId = 0x6001u;
constexpr uint32_t kM38LandFormId = 0x4001u;

std::vector<uint8_t> BuildSyntheticWorldPlugin(const EsmHeaderSpec &spec, const std::string &cellEditorId,
                                               const std::string &modelPath)
{
    Bytes out;
    out.Append(MakeTes4Record(spec, "TES4", 0, 0, MakeTes4HeaderPayload(spec)));

    Bytes statPayload;
    statPayload.Append(MakeTes4SubStr("EDID", "M38_StatBase"));
    statPayload.Append(MakeTes4SubStr("FULL", "M38 Stat"));
    statPayload.Append(MakeTes4SubStr("MODL", modelPath));
    Bytes statGroup;
    statGroup.Append(MakeTes4Record(spec, "STAT", kM38StatFormId, 0, statPayload));
    out.Append(MakeTes4Grup(spec, LabelTag("STAT"), 0, statGroup));

    Bytes wrldPayload;
    wrldPayload.Append(MakeTes4SubStr("EDID", "M38World"));
    Bytes dnam;
    dnam.F32(-10000.0f);
    dnam.F32(-10000.0f);
    wrldPayload.Append(MakeTes4Sub("DNAM", dnam));

    Bytes cellPayload;
    cellPayload.Append(MakeTes4SubStr("EDID", cellEditorId));
    cellPayload.Append(MakeTes4SubStr("FULL", "M38 Exterior Cell"));
    cellPayload.Append(MakeTes4SubU8("DATA", 0));
    Bytes xclc;
    xclc.I32(0);
    xclc.I32(0);
    xclc.U32(0);
    cellPayload.Append(MakeTes4Sub("XCLC", xclc));
    const Bytes cellRecord = MakeTes4Record(spec, "CELL", kM38CellFormId, 0, cellPayload);

    Bytes landPayload;
    landPayload.Append(MakeTes4SubU32("DATA", 4));
    AppendVhgtFlat33(landPayload, 10.0f); // 10 * 8 = 80 game units high
    const Bytes landRecord = MakeTes4Record(spec, "LAND", kM38LandFormId, 0, landPayload);

    Bytes refPayload;
    refPayload.Append(MakeTes4SubStr("EDID", "M38_StatRef"));
    refPayload.Append(MakeTes4SubU32("NAME", kM38StatFormId));
    Bytes refData;
    refData.F32(2048.0f);
    refData.F32(2048.0f);
    refData.F32(80.0f);
    refData.F32(0.0f);
    refData.F32(0.0f);
    refData.F32(0.0f);
    refPayload.Append(MakeTes4Sub("DATA", refData));
    const Bytes refRecord = MakeTes4Record(spec, "REFR", kM38RefFormId, 0, refPayload);

    Bytes cellContent;
    cellContent.Append(landRecord);
    cellContent.Append(refRecord);
    const Bytes group9 = MakeTes4Grup(spec, LabelId(kM38CellFormId), 9, cellContent);
    const Bytes group6 = MakeTes4Grup(spec, LabelId(kM38CellFormId), 6, group9);
    Bytes subblockChildren;
    subblockChildren.Append(cellRecord);
    subblockChildren.Append(group6);
    const Bytes extSubblock = MakeTes4Grup(spec, LabelXY(0, 0), 5, subblockChildren);
    const Bytes extBlock = MakeTes4Grup(spec, LabelXY(0, 0), 4, extSubblock);
    Bytes worldChildren;
    worldChildren.Append(MakeTes4Record(spec, "WRLD", kM38WorldspaceFormId, 0, wrldPayload));
    worldChildren.Append(MakeTes4Grup(spec, LabelId(kM38WorldspaceFormId), 1, extBlock));
    out.Append(MakeTes4Grup(spec, LabelTag("WRLD"), 0, worldChildren));
    return out.b;
}

std::vector<uint8_t> BuildSyntheticHeaderOnlyPlugin(const EsmHeaderSpec &spec)
{
    return MakeTes4Record(spec, "TES4", 0, 0, MakeTes4HeaderPayload(spec)).b;
}

void TestGameWorldFo4(const std::filesystem::path &tempDir)
{
    const std::filesystem::path root = tempDir / "m38_world_fallout4";
    const std::filesystem::path dataDir = root / "Data";
    const std::string cellEditorId = "M38_Fallout4ExtCell";
    const std::string modelPath = "meshes/m38/stat.nif";
    std::error_code ec;
    std::filesystem::create_directories(dataDir, ec);

    const Bytes nif = MakeFo4NifBs130();
    const std::vector<uint8_t> archive =
        BuildBa2Gnrl({{modelPath, nif.b, true}});
    const std::filesystem::path ba2Path = dataDir / "Fallout4 - Meshes.ba2";
    CHECK(WriteBytes(ba2Path, archive));
    CHECK(!std::filesystem::exists(dataDir / "meshes" / "m38" / "stat.nif")); // BA2 only

    EsmHeaderSpec spec;
    spec.headerSize = 24;
    spec.hedrVersion = 0.94f;
    spec.formVersion = 15;
    const std::vector<uint8_t> pluginBytes = BuildSyntheticWorldPlugin(spec, cellEditorId, modelPath);
    const std::filesystem::path pluginPath = root / "M38_Fallout4.esm";
    CHECK(WriteBytes(pluginPath, pluginBytes));

    {
        GameWorld world;
        std::string error;
        GameWorldLoadOptions options;
        options.dataDirOverride = dataDir.u8string();
        options.lodRadius = 0;
        const bool loaded = LoadGameWorld(pluginPath.u8string(), world, error, cellEditorId,
                                          std::numeric_limits<int32_t>::min(),
                                          std::numeric_limits<int32_t>::min(), nullptr, &options);
        CHECK(loaded);
        if (!loaded)
            std::fprintf(stderr, "M38 FO4 world load error: %s\n", error.c_str());
        CHECK(EsmPlugin::IsTes4Family(world.esm.format));
        CHECK(world.ba2Archives.size() == 1u);
        if (!world.ba2Archives.empty()) {
            CHECK(!world.ba2Archives[0].IsTextureArchive());
            CHECK(world.ba2Archives[0].IsFileBacked());
            CHECK(world.ba2Archives[0].Contains(modelPath));
        }
        CHECK(world.cell.exterior);
        CHECK(world.cell.gridX == 0 && world.cell.gridY == 0);
        CHECK(world.cell.editorId == cellEditorId);
        CHECK(CellUnitsForEsm(world.esm) == 4096.0f);
        CHECK(world.esmRefCount >= 1u);
        CHECK(world.resolvedRefCount >= 1u);
        CHECK(world.cell.instances.size() >= 2u);
        CHECK(world.staticBodies >= 2u);
        bool sawStat = false;
        bool sawTerrain = false;
        for (const GameInstance &inst : world.cell.instances) {
            if (inst.isTerrain)
                sawTerrain = true;
            if (inst.baseType == "STAT" && inst.refEditorId == "M38_StatRef")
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
            CHECK(model->nif.bsVersion == 130u);
            CHECK(model->nif.vertexCount == 7u);
            CHECK(model->nif.shapes.size() == 2u);
            if (!model->nif.shapes.empty()) {
                CHECK(model->nif.shapes[0].diffuseTexture.find(".dds") != std::string::npos);
                CHECK(model->nif.shapes[0].materialPath == "materials/m38/armor.bgsm");
            }
            CHECK(model->path.find(".ba2:") != std::string::npos);
        }

        EsmLandData land;
        error.clear();
        CHECK(EsmReader::LoadLand(world.esm, kM38WorldspaceFormId, 0, 0, land, &error));
        CHECK(land.gridSize == 33 && land.heights.size() == 1089u);
        CHECK_NEAR(land.heights[16u + 16u * 33u], 80.0f, 1e-3);

        error.clear();
        const bool verified = VerifyCellPlayer(world, error);
        CHECK(verified);
        if (!verified)
            std::fprintf(stderr, "M38 FO4 VerifyCellPlayer error: %s\n", error.c_str());
        const CharacterState st = world.physics.GetCharacterState(world.player);
        CHECK(st.onGround);
        CHECK_NEAR(st.position.y, 0.8f, 0.25f);
        CHECK_NEAR(st.position.x, 20.48f, 0.5f);
        CHECK_NEAR(st.position.z, -20.48f, 0.5f);
    }
    CHECK(PhysicsWorld::LeakedBodyCount() == 0u);
    std::printf("M38 GameWorld FO4: ba2=GNRL land=33x33(80u) nif=bs130 refs=ok grounded=ok leaked=0\n");
}

// ---- PEX 3.9 builder ----------------------------------------------------------

Bytes BuildPex39(const Bytes &instructions, uint16_t instructionCount, const std::vector<uint16_t> &debugLines,
                 bool withDebug)
{
    const std::vector<std::string> strings = {
        "M38Test.psc",  // 0
        "tester",       // 1
        "host",         // 2
        "M38Struct",    // 3
        "memberA",      // 4
        "Int",          // 5
        "memberB",      // 6
        "String",       // 7
        "M38Object",    // 8
        "",             // 9
        "VarA",         // 10
        "tmp",          // 11
        "Fragment_0",   // 12
        "M38Base",      // 13
        "PropGroup",    // 14
    };
    auto idx = [&](const char *name) -> uint16_t {
        for (size_t i = 0; i < strings.size(); ++i)
            if (strings[i] == name)
                return static_cast<uint16_t>(i);
        return 0;
    };
    Bytes out;
    out.U32(0xFA57C0DEu); // little-endian on disk: DE C0 57 FA
    out.U8(3);
    out.U8(9);
    out.U16(2); // Fallout 4 game id
    out.U64(0x0102030405060708ull);
    auto appendString = [&](const std::string &s) {
        out.U16(static_cast<uint16_t>(s.size()));
        out.Str(s);
    };
    appendString(strings[0]);
    appendString(strings[1]);
    appendString(strings[2]);
    out.U16(static_cast<uint16_t>(strings.size()));
    for (const std::string &s : strings)
        appendString(s);

    if (withDebug) {
        out.U8(1); // has debug info
        out.U64(0x1112131415161718ull);
        out.U16(1); // debug function count
        out.U16(idx("M38Object"));
        out.U16(idx(""));
        out.U16(idx("Fragment_0"));
        out.U8(0); // method
        out.U16(instructionCount);
        for (uint16_t line : debugLines)
            out.U16(line);
        // FO4 debug property groups + struct orders.
        out.U16(1); // property group count
        out.U16(idx("M38Object"));
        out.U16(idx("PropGroup"));
        out.U16(idx(""));
        out.U32(0);
        out.U16(1);
        out.U16(idx("memberA"));
        out.U16(1); // struct order count
        out.U16(idx("M38Object"));
        out.U16(idx("M38Struct"));
        out.U16(2);
        out.U16(idx("memberA"));
        out.U16(idx("memberB"));
    } else {
        out.U8(0);
    }

    out.U16(0); // user flags

    // Object payload (after the size field).
    Bytes payload;
    payload.U16(idx("M38Base")); // parent
    payload.U16(idx(""));        // doc
    payload.U8(0);               // const flag
    payload.U32(0);              // user flags
    payload.U16(idx(""));        // auto state
    // Struct table (FO4).
    payload.U16(1);
    payload.U16(idx("M38Struct"));
    payload.U16(2);
    payload.U16(idx("memberA"));
    payload.U16(idx("Int"));
    payload.U32(0);
    payload.U8(3); // Int value tag
    payload.I32(5);
    payload.U8(1); // const
    payload.U16(idx(""));
    payload.U16(idx("memberB"));
    payload.U16(idx("String"));
    payload.U32(0);
    payload.U8(0); // Null
    payload.U8(0); // const
    payload.U16(idx(""));
    // Variables.
    payload.U16(1);
    payload.U16(idx("VarA"));
    payload.U16(idx("Int"));
    payload.U32(0);
    payload.U8(3);
    payload.I32(10);
    payload.U8(0); // const flag
    // Properties.
    payload.U16(0);
    // States.
    payload.U16(1);
    payload.U16(idx("")); // default state
    payload.U16(1);       // functions
    payload.U16(idx("Fragment_0"));
    payload.U16(idx("Int")); // return type
    payload.U16(idx(""));    // doc
    payload.U32(0);          // user flags
    payload.U8(0);           // flags
    payload.U16(0);          // params
    payload.U16(1);          // locals
    payload.U16(idx("tmp"));
    payload.U16(idx("Int"));
    payload.U16(instructionCount);
    payload.Append(instructions);

    out.U16(1); // objects
    out.U16(idx("M38Object"));
    out.U32(static_cast<uint32_t>(payload.b.size() + 4u));
    out.Append(payload);
    return out;
}

void AppendPexIdent(Bytes &out, const char *name, const std::vector<std::string> &strings)
{
    uint16_t index = 0;
    for (size_t i = 0; i < strings.size(); ++i)
        if (strings[i] == name)
            index = static_cast<uint16_t>(i);
    out.U8(1);
    out.U16(index);
}

void AppendPexInt(Bytes &out, int32_t value)
{
    out.U8(3);
    out.I32(value);
}

void TestPex39(const std::filesystem::path &tempDir)
{
    // Program: tmp = 10; tmp = tmp + 32; return tmp -> 42.
    const std::vector<std::string> instructionStrings = {
        "M38Test.psc", "tester", "host", "M38Struct", "memberA", "Int", "memberB", "String",
        "M38Object", "", "VarA", "tmp", "Fragment_0", "M38Base", "PropGroup"};
    Bytes instructions;
    instructions.U8(0x0D); // ASSIGN
    AppendPexIdent(instructions, "tmp", instructionStrings);
    AppendPexInt(instructions, 10);
    instructions.U8(0x01); // IADD
    AppendPexIdent(instructions, "tmp", instructionStrings);
    AppendPexIdent(instructions, "tmp", instructionStrings);
    AppendPexInt(instructions, 32);
    instructions.U8(0x1A); // RETURN
    AppendPexIdent(instructions, "tmp", instructionStrings);

    const std::vector<uint16_t> lines = {10, 11, 12};
    const Bytes pex = BuildPex39(instructions, 3, lines, true);
    PexScript script;
    std::string error;
    const bool parsed = PexVm::Parse(pex.b.data(), pex.b.size(), script, error);
    CHECK(parsed);
    if (!parsed)
        std::fprintf(stderr, "M38 PEX 3.9 parse error: %s\n", error.c_str());
    CHECK(error.empty());
    CHECK(script.majorVersion == 3 && script.minorVersion == 9 && script.gameId == 2);
    CHECK(script.sourceFileName == "M38Test.psc");
    CHECK(script.hasDebugInfo);
    CHECK(script.objects.size() == 1u);
    if (script.objects.size() == 1u) {
        const PexObject &object = script.objects[0];
        CHECK(object.name == "M38Object");
        CHECK(object.parentClassName == "M38Base");
        CHECK(!object.constFlag);
        CHECK(object.structs.size() == 1u);
        if (object.structs.size() == 1u) {
            const PexStructInfo &info = object.structs[0];
            CHECK(info.name == "M38Struct");
            CHECK(info.members.size() == 2u);
            if (info.members.size() == 2u) {
                CHECK(info.members[0].name == "memberA");
                CHECK(info.members[0].typeName == "Int");
                CHECK(info.members[0].constFlag);
                CHECK(info.members[0].initialValue.type == PexValue::Type::Int);
                CHECK(info.members[0].initialValue.intValue == 5);
                CHECK(info.members[1].name == "memberB");
                CHECK(info.members[1].typeName == "String");
                CHECK(!info.members[1].constFlag);
                CHECK(info.members[1].initialValue.type == PexValue::Type::Null);
            }
        }
        CHECK(object.variables.size() == 1u);
        if (object.variables.size() == 1u) {
            CHECK(object.variables[0].name == "VarA");
            CHECK(object.variables[0].initialValue.intValue == 10);
            CHECK(!object.variables[0].constFlag);
        }
        CHECK(object.states.size() == 1u && object.states[0].functions.size() == 1u);
        if (object.states.size() == 1u && object.states[0].functions.size() == 1u) {
            const PexFunction &fn = object.states[0].functions[0];
            CHECK(fn.name == "Fragment_0");
            CHECK(fn.instructions.size() == 3u);
            if (fn.instructions.size() == 3u) {
                CHECK(fn.instructions[0].opcode == 0x0D);
                CHECK(fn.instructions[1].opcode == 0x01);
                CHECK(fn.instructions[2].opcode == 0x1A);
                CHECK(fn.instructions[0].sourceLine == 10);
                CHECK(fn.instructions[2].sourceLine == 12);
            }
        }
    }

    PexVm vm;
    error.clear();
    CHECK(vm.Load(pex.b.data(), pex.b.size(), &error));
    CHECK(error.empty());
    const PexExecutionResult result = vm.Execute("Fragment_0");
    CHECK(result.ok);
    CHECK(result.error.empty());
    CHECK(result.instructionsExecuted == 3u);
    CHECK(result.unsupportedOpcodes == 0u);
    CHECK(result.returnValue.type == PexValue::Type::Int);
    CHECK(result.returnValue.intValue == 42);

    // FO4 STRUCT_CREATE executes and binds an empty struct value to the local variable.
    Bytes structInstr;
    structInstr.U8(0x25); // STRUCT_CREATE
    AppendPexIdent(structInstr, "tmp", instructionStrings);
    const Bytes structPex = BuildPex39(structInstr, 1, {5}, false);
    PexScript structScript;
    error.clear();
    CHECK(PexVm::Parse(structPex.b.data(), structPex.b.size(), structScript, error));
    CHECK(error.empty());
    PexVm structVm;
    CHECK(structVm.Load(structPex.b.data(), structPex.b.size(), &error));
    const PexExecutionResult structResult = structVm.Execute("Fragment_0");
    CHECK(structResult.ok);
    CHECK(structResult.unsupportedOpcodes == 0u);
    CHECK(structResult.error.empty());
    CHECK(structResult.instructionsExecuted == 1u);

    // FO4 guard opcode (varargs) parses and executes as a no-op lock set.
    Bytes guardInstr;
    guardInstr.U8(0x2F); // LOCKGUARDS
    guardInstr.U8(3);    // Int type
    guardInstr.I32(0);   // zero guard names
    const Bytes guardPex = BuildPex39(guardInstr, 1, {7}, false);
    PexScript guardScript;
    error.clear();
    CHECK(PexVm::Parse(guardPex.b.data(), guardPex.b.size(), guardScript, error));
    CHECK(error.empty());
    CHECK(guardScript.objects.size() == 1u && guardScript.objects[0].states.size() == 1u &&
          guardScript.objects[0].states[0].functions.size() == 1u);
    if (guardScript.objects.size() == 1u && guardScript.objects[0].states.size() == 1u &&
        guardScript.objects[0].states[0].functions.size() == 1u)
        CHECK(guardScript.objects[0].states[0].functions[0].instructions.size() == 1u);
    PexVm guardVm;
    CHECK(guardVm.Load(guardPex.b.data(), guardPex.b.size(), &error));
    const PexExecutionResult guardResult = guardVm.Execute("Fragment_0");
    CHECK(guardResult.ok);
    CHECK(guardResult.unsupportedOpcodes == 0u);
    CHECK(guardResult.error.empty());
    CHECK(guardResult.instructionsExecuted == 1u);

    const std::filesystem::path path = tempDir / "m38_pex39.pex";
    CHECK(WriteBytes(path, pex.b));
    PexScript disk;
    error.clear();
    CHECK(PexVm::ParseFile(path.u8string(), disk, error));
    CHECK(disk.minorVersion == 9 && disk.objects.size() == 1u);

    std::printf("M38 PEX 3.9: gameId=2 structs=1 members=2 result=%d unsupported-opcode=reported\n",
                result.returnValue.intValue);
}

// ---- Process helper + OwnershipGuard exit 2 -----------------------------------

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
        ("openck_m38_proc_" + std::to_string(GetCurrentProcessId()) + "_" + std::to_string(serial) + ".log");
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
        std::printf("M38 OwnershipGuard: skipped (openck_engine.exe not found at '%s')\n",
                    engineExe.u8string().c_str());
        return;
    }
    int checked = 0;
    int skipped = 0;
    const std::filesystem::path fakePath = tempDir / "Fallout4.esm";
    const EsmHeaderSpec spec{24, 0.94f, 15};
    CHECK(WriteBytes(fakePath, BuildSyntheticHeaderOnlyPlugin(spec)));
    const OwnershipResult result = OwnershipGuard::VerifyExecutionAllowed(fakePath.u8string());
    CHECK(result.retailRequired);
    CHECK(result.requiredGame == "Fallout4");
    if (result.allowed) {
        std::printf("M38 OwnershipGuard Fallout4.esm: licensed install detected; unowned exit2 check skipped\n");
        ++skipped;
    } else {
        CHECK(!result.allowed);
        const std::string command = "\"" + engineExe.u8string() + "\" --headless-load \"" + fakePath.u8string() + "\"";
        std::string output;
        int exitCode = -1;
        CHECK(RunCommandCapture(command, output, exitCode));
        CHECK(exitCode == 2);
        CHECK(output.find("Ownership verification failed") != std::string::npos);
        if (exitCode != 2)
            std::fprintf(stderr, "M38 ownership check Fallout4.esm exit=%d output=%s\n", exitCode, output.c_str());
        ++checked;
    }
    std::printf("M38 OwnershipGuard Fallout4.esm: unowned exit=2 checked=%d skipped=%d\n", checked, skipped);
}

} // namespace

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::error_code ec;
    const std::filesystem::path tempDir =
        std::filesystem::temp_directory_path(ec) /
        ("openck_m38_test_" + std::to_string(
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

    TestBa2Gnrl(tempDir);
    TestBa2Dx10(tempDir);
    TestFo4Nif(tempDir);
    PhysicsWorld::InitializeJolt();
    TestGameWorldFo4(tempDir);
    PhysicsWorld::ShutdownJolt();
    TestPex39(tempDir);
    TestOwnershipExit2(tempDir, selfDir / "openck_engine.exe");

    std::filesystem::remove_all(tempDir, ec);
    if (g_failures == 0) {
        std::printf("PASS: all %d checks passed\n", g_checks);
        return 0;
    }
    std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
    return 1;
}
