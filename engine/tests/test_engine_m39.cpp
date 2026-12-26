// OpenCK v3.0 M39 tests: Starfield BA2 v2/v3 (zlib & raw LZ4 block),
// Creation Engine 2 .mesh geometry reader, and OwnershipGuard Starfield check.
#include "io/Ba2Reader.hpp"
#include "io/MeshReader.hpp"
#include "render/ImageLoader.hpp"
#include "security/OwnershipGuard.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <lz4.h>
#include <zlib.h>

namespace {

int gChecks = 0;
int gFailures = 0;

void Check(bool cond, const char *expr, int line)
{
    ++gChecks;
    if (!cond) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

void PutU16(std::vector<uint8_t> &b, uint16_t v)
{
    b.push_back(static_cast<uint8_t>(v & 0xffu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
}

void PutI16(std::vector<uint8_t> &b, int16_t v)
{
    PutU16(b, static_cast<uint16_t>(v));
}

void PutU32(std::vector<uint8_t> &b, uint32_t v)
{
    b.push_back(static_cast<uint8_t>(v & 0xffu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xffu));
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xffu));
}

void PutU64(std::vector<uint8_t> &b, uint64_t v)
{
    PutU32(b, static_cast<uint32_t>(v & 0xffffffffu));
    PutU32(b, static_cast<uint32_t>((v >> 32) & 0xffffffffu));
}

void PutF32(std::vector<uint8_t> &b, float v)
{
    uint32_t u = 0;
    std::memcpy(&u, &v, sizeof(u));
    PutU32(b, u);
}

void PutBytes(std::vector<uint8_t> &b, const void *src, size_t n)
{
    const auto *p = static_cast<const uint8_t *>(src);
    b.insert(b.end(), p, p + n);
}

void SetU64(std::vector<uint8_t> &b, size_t off, uint64_t v)
{
    for (int i = 0; i < 8; ++i)
        b[off + i] = static_cast<uint8_t>((v >> (i * 8)) & 0xffu);
}

std::vector<uint8_t> ZlibPack(const std::vector<uint8_t> &src)
{
    uLongf cap = compressBound(static_cast<uLong>(src.size()));
    std::vector<uint8_t> out(cap);
    const int rc = compress(out.data(), &cap, src.data(), static_cast<uLong>(src.size()));
    CHECK(rc == Z_OK);
    out.resize(cap);
    return out;
}

std::vector<uint8_t> Lz4Pack(const std::vector<uint8_t> &src)
{
    const int cap = LZ4_compressBound(static_cast<int>(src.size()));
    std::vector<uint8_t> out(static_cast<size_t>(cap));
    const int n = LZ4_compress_default(reinterpret_cast<const char *>(src.data()),
                                       reinterpret_cast<char *>(out.data()),
                                       static_cast<int>(src.size()), cap);
    CHECK(n > 0);
    out.resize(static_cast<size_t>(std::max(n, 0)));
    return out;
}

std::vector<uint8_t> BuildBa2Gnrl(uint32_t version, uint32_t v3Method,
                                  const std::string &name,
                                  const std::vector<uint8_t> &raw,
                                  bool compressPayload)
{
    std::vector<uint8_t> out;
    PutBytes(out, "BTDX", 4);
    PutU32(out, version);
    PutBytes(out, "GNRL", 4);
    PutU32(out, 1u);
    const size_t nameOffPos = out.size();
    PutU64(out, 0u);
    if (version == 2u) {
        PutU32(out, 1u);
        PutU32(out, 0u);
    } else if (version == 3u) {
        PutU32(out, 1u);
        PutU32(out, 0u);
        PutU32(out, v3Method);
    }
    std::vector<uint8_t> stored = raw;
    uint32_t packedSize = 0;
    if (compressPayload) {
        stored = (version == 3u && v3Method == 3u) ? Lz4Pack(raw) : ZlibPack(raw);
        packedSize = static_cast<uint32_t>(stored.size());
    }
    const size_t entryOffPos = out.size() + 16;
    PutU32(out, 0x12345678u);
    PutBytes(out, "txt\0", 4);
    PutU32(out, 0u);
    PutU32(out, 0x00100100u);
    PutU64(out, 0u);
    PutU32(out, packedSize);
    PutU32(out, static_cast<uint32_t>(raw.size()));
    PutU32(out, 0xBAADF00Du);

    const uint64_t payloadOff = out.size();
    SetU64(out, entryOffPos, payloadOff);
    PutBytes(out, stored.data(), stored.size());

    const uint64_t nameTableOff = out.size();
    SetU64(out, nameOffPos, nameTableOff);
    PutU16(out, static_cast<uint16_t>(name.size() + 1));
    PutBytes(out, name.data(), name.size());
    out.push_back(0);
    return out;
}

std::vector<uint8_t> BuildBa2Dx10V3Lz4(const std::string &name,
                                       uint16_t width, uint16_t height,
                                       uint8_t dxgiFormat,
                                       const std::vector<uint8_t> &payload)
{
    std::vector<uint8_t> packed = Lz4Pack(payload);
    std::vector<uint8_t> out;
    PutBytes(out, "BTDX", 4);
    PutU32(out, 3u);
    PutBytes(out, "DX10", 4);
    PutU32(out, 1u);
    const size_t nameOffPos = out.size();
    PutU64(out, 0u);
    PutU32(out, 1u);
    PutU32(out, 0u);
    PutU32(out, 3u); // raw LZ4 block

    // 24-byte DX10 texture header
    PutU32(out, 0xABCDEF01u); // nameHash
    PutBytes(out, "dds\0", 4);
    PutU32(out, 0u); // dirHash
    out.push_back(0); // unk0C
    out.push_back(1); // numChunks
    PutU16(out, 24u); // chunkHdrLen
    PutU16(out, height);
    PutU16(out, width);
    out.push_back(1); // numMips
    out.push_back(dxgiFormat);
    out.push_back(0); // flags
    out.push_back(8); // linear tileMode

    // 24-byte chunk header
    const size_t chunkOffPos = out.size();
    PutU64(out, 0u);
    PutU32(out, static_cast<uint32_t>(packed.size()));
    PutU32(out, static_cast<uint32_t>(payload.size()));
    PutU16(out, 0u);
    PutU16(out, 0u);
    PutU32(out, 0xBAADF00Du);

    const uint64_t payloadOff = out.size();
    SetU64(out, chunkOffPos, payloadOff);
    PutBytes(out, packed.data(), packed.size());

    const uint64_t nameTableOff = out.size();
    SetU64(out, nameOffPos, nameTableOff);
    PutU16(out, static_cast<uint16_t>(name.size() + 1));
    PutBytes(out, name.data(), name.size());
    out.push_back(0);
    return out;
}

std::vector<uint8_t> BuildSyntheticCe2Mesh()
{
    std::vector<uint8_t> b;
    PutU32(b, 1u); // version
    PutU32(b, 3u); // 1 triangle (3 indices)
    PutU16(b, 0u);
    PutU16(b, 1u);
    PutU16(b, 2u);
    PutF32(b, 2.0f); // maxCoord scale (metres)
    PutU32(b, 0u);   // weightsPerVertex
    PutU32(b, 3u);   // numPositions
    PutI16(b, 0); PutI16(b, 0); PutI16(b, 0);
    PutI16(b, 16383); PutI16(b, 0); PutI16(b, 0);
    PutI16(b, 0); PutI16(b, 16383); PutI16(b, 0);
    // UV1 (3 half-float pairs: 0.0, 1.0)
    PutU32(b, 3u);
    PutU16(b, 0x0000u); PutU16(b, 0x0000u);
    PutU16(b, 0x3C00u); PutU16(b, 0x0000u);
    PutU16(b, 0x0000u); PutU16(b, 0x3C00u);
    // UV2 (0)
    PutU32(b, 0u);
    // Colors (3 RGBA8)
    PutU32(b, 3u);
    for (int i = 0; i < 3; ++i) {
        b.push_back(255); b.push_back(200); b.push_back(150); b.push_back(255);
    }
    // Normals (0 -> derive)
    PutU32(b, 0u);
    return b;
}

bool WriteFileBytes(const std::filesystem::path &path, const std::vector<uint8_t> &bytes)
{
    std::ofstream f(path, std::ios::binary);
    if (!f)
        return false;
    f.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(f);
}

void TestBa2V2AndV3(const std::filesystem::path &tmp)
{
    const std::string text = "Starfield OpenCK M39 lazy BA2 test payload!";
    const std::vector<uint8_t> raw(text.begin(), text.end());
    std::string err;

    // v2 GNRL zlib
    const auto v2Path = tmp / "m39_v2_gnrl.ba2";
    CHECK(WriteFileBytes(v2Path, BuildBa2Gnrl(2u, 0u, "misc/hello_v2.txt", raw, true)));
    openck::Ba2Reader r2;
    CHECK(r2.LoadFile(v2Path.u8string(), &err));
    CHECK(r2.IsFileBacked());
    CHECK(r2.Version() == 2u);
    CHECK(!r2.UsesLz4());
    std::vector<uint8_t> out;
    CHECK(r2.Extract("misc/hello_v2.txt", out, &err));
    CHECK(out == raw);

    // v3 GNRL raw LZ4 block
    const auto v3Path = tmp / "m39_v3_lz4.ba2";
    CHECK(WriteFileBytes(v3Path, BuildBa2Gnrl(3u, 3u, "misc/hello_v3.txt", raw, true)));
    openck::Ba2Reader r3;
    CHECK(r3.LoadFile(v3Path.u8string(), &err));
    CHECK(r3.IsFileBacked());
    CHECK(r3.Version() == 3u);
    CHECK(r3.UsesLz4());
    CHECK(r3.Extract("misc/hello_v3.txt", out, &err));
    CHECK(out == raw);

    // v3 DX10 LZ4 texture (4x4 BC1 = 8 bytes)
    const std::vector<uint8_t> bc1Block(8, 0xFFu);
    const auto v3TexPath = tmp / "m39_v3_dx10.ba2";
    CHECK(WriteFileBytes(v3TexPath, BuildBa2Dx10V3Lz4("textures/m39/test.dds", 4u, 4u, 71u, bc1Block)));
    openck::Ba2Reader rTex;
    CHECK(rTex.LoadFile(v3TexPath.u8string(), &err));
    CHECK(rTex.IsTextureArchive());
    CHECK(rTex.Version() == 3u && rTex.UsesLz4());
    CHECK(rTex.Extract("textures/m39/test.dds", out, &err));
    CHECK(out.size() == 148u + 8u);
    CHECK(std::memcmp(out.data(), "DDS ", 4) == 0);
    openck::RgbaImage img;
    CHECK(openck::DecodeTextureMemory(out.data(), out.size(), img, err));
    CHECK(img.width == 4 && img.height == 4);

    // Corrupt / unsupported v3 method rejected
    auto badMethod = BuildBa2Gnrl(3u, 99u, "misc/bad.txt", raw, false);
    openck::Ba2Reader rBad;
    CHECK(!rBad.LoadMemory(badMethod.data(), badMethod.size(), &err));

    std::vector<uint8_t> trunc = BuildBa2Gnrl(2u, 0u, "misc/t.txt", raw, false);
    trunc.resize(28u);
    CHECK(!rBad.LoadMemory(trunc.data(), trunc.size(), &err));

    std::printf("M39 BA2 v2/v3: v2_zlib=ok v3_lz4_gnrl=ok v3_lz4_dx10_dds=4x4 corrupt=rejected\n");
}

void TestCe2MeshReader()
{
    const auto bytes = BuildSyntheticCe2Mesh();
    openck::NifModel model;
    std::string err;
    CHECK(openck::MeshReader::Parse(bytes.data(), bytes.size(), model, err));
    CHECK(model.bsVersion == 170u);
    CHECK(model.vertexCount == 3u && model.triangleCount == 1u);
    CHECK(model.shapes.size() == 1u && model.indices.size() == 3u);
    CHECK(std::fabs(model.vertices[1].px - 1.0f) < 0.01f);
    CHECK(std::fabs(model.vertices[2].pz + 1.0f) < 0.01f);
    CHECK(std::fabs(model.vertices[1].u - 1.0f) < 0.01f);
    CHECK(std::fabs(model.vertices[0].ny - 1.0f) < 0.01f || std::fabs(model.vertices[0].ny + 1.0f) < 0.01f);

    // Truncated rejected
    auto trunc = bytes;
    trunc.resize(12);
    CHECK(!openck::MeshReader::Parse(trunc.data(), trunc.size(), model, err));
    std::printf("M39 CE2 .mesh: version=1 verts=3 tris=1 scale+uv+normals=ok truncated=rejected\n");
}

void TestLiveStarfieldCkBa2()
{
    const std::filesystem::path ckBa2 =
        "C:/Program Files (x86)/Steam/steamapps/common/Starfield/Data/CreationKit - Shaders.ba2";
    if (!std::filesystem::is_regular_file(ckBa2)) {
        std::printf("M39 live Starfield CK BA2: skipped (not installed)\n");
        return;
    }
    openck::Ba2Reader r;
    std::string err;
    CHECK(r.LoadFile(ckBa2.u8string(), &err));
    CHECK(r.IsFileBacked());
    CHECK(r.Version() == 2u);
    CHECK(r.EntryCount() >= 1u);
    const std::string firstName = r.EntryNames().front();
    std::vector<uint8_t> out;
    CHECK(r.Extract(firstName, out, &err));
    CHECK(!out.empty());
    std::printf("M39 live Starfield CK BA2: version=%u entries=%zu first='%s' bytes=%zu file_backed=1\n",
                r.Version(), r.EntryCount(), firstName.c_str(), out.size());
}

void TestOwnershipGuardStarfield(const std::filesystem::path &tmp)
{
    const auto fakeEsm = tmp / "Starfield.esm";
    std::vector<uint8_t> esm;
    PutBytes(esm, "TES4", 4);
    PutU32(esm, 0u);
    PutU32(esm, 0u);
    PutU32(esm, 0u);
    PutU32(esm, 0u);
    PutU32(esm, 0u);
    CHECK(WriteFileBytes(fakeEsm, esm));
    const auto result = openck::OwnershipGuard::VerifyExecutionAllowed(fakeEsm.u8string());
    const bool blocked = !result.allowed;
    std::printf("M39 OwnershipGuard Starfield.esm: %s (base game not installed=%d)\n",
                blocked ? "blocked" : "allowed", blocked ? 1 : 0);
    // Starfield base game is not installed on this host (only CK), so unowned Starfield.esm must be blocked.
    const std::filesystem::path sfEsm = "C:/Program Files (x86)/Steam/steamapps/common/Starfield/Data/Starfield.esm";
    if (!std::filesystem::is_regular_file(sfEsm))
        CHECK(blocked);
}

} // namespace

int main()
{
    const auto tmp = std::filesystem::temp_directory_path() / "openck_m39_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);

    TestBa2V2AndV3(tmp);
    TestCe2MeshReader();
    TestLiveStarfieldCkBa2();
    TestOwnershipGuardStarfield(tmp);

    std::filesystem::remove_all(tmp, ec);
    if (gFailures != 0) {
        std::fprintf(stderr, "FAIL: %d/%d checks failed\n", gFailures, gChecks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", gChecks);
    return 0;
}
