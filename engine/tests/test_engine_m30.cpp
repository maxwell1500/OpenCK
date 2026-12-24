// Standalone M30 test (no Qt): compressed DDS raw-mip parser, OPENCK_MAX_TEX_DIM mip
// skip / RGBA downsample, view-distance/LOD clamping + fog mapping, and conditional
// live Skyrim Riverwood screenshot + travel benchmark memory reporting.
#define _CRT_SECURE_NO_WARNINGS
#include "PhysicsWorld.hpp"
#include "render/GameWorld.hpp"
#include "render/GlRenderer.hpp"
#include "render/ImageLoader.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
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
    void U32(uint32_t v)
    {
        b.push_back(static_cast<uint8_t>(v & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 16) & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 24) & 0xff));
    }
    void Str(const char *s)
    {
        b.insert(b.end(), reinterpret_cast<const uint8_t *>(s),
                 reinterpret_cast<const uint8_t *>(s) + std::strlen(s));
    }
    void Zeros(size_t n) { b.insert(b.end(), n, 0); }
    void Append(const Bytes &other) { b.insert(b.end(), other.b.begin(), other.b.end()); }
};

Bytes BuildDds(bool dx10, uint32_t fourCC, uint32_t dxgi, uint32_t width, uint32_t height, uint32_t mipCount,
               const Bytes &payload)
{
    Bytes out;
    out.Str("DDS ");
    out.U32(124);
    out.U32(0x00081007u);
    out.U32(height);
    out.U32(width);
    out.U32(0);
    out.U32(0);
    out.U32(mipCount);
    out.Zeros(44);
    out.U32(32);       // pixel format size
    out.U32(0x4u);     // DDPF_FOURCC
    out.U32(fourCC);
    out.Zeros(20);
    out.Zeros(20);
    if (dx10) {
        out.U32(dxgi);
        out.U32(3u); // D3D10_RESOURCE_DIMENSION_TEXTURE2D
        out.U32(0);
        out.U32(1); // arraySize
        out.U32(0);
    }
    out.Append(payload);
    return out;
}

Bytes MakeCompressedPayload(DdsCompressedFormat format, uint32_t width, uint32_t height, uint32_t mipCount,
                            bool bc7Valid = true)
{
    const size_t blockBytes =
        (format == DdsCompressedFormat::Bc1 || format == DdsCompressedFormat::Bc4) ? 8u : 16u;
    Bytes payload;
    uint32_t w = width, h = height;
    for (uint32_t level = 0; level < mipCount; ++level) {
        const size_t blocks = size_t((w + 3u) / 4u) * size_t((h + 3u) / 4u);
        const size_t start = payload.b.size();
        payload.Zeros(blocks * blockBytes);
        if (format == DdsCompressedFormat::Bc7 && bc7Valid) {
            for (size_t block = 0; block < blocks; ++block)
                payload.b[start + block * 16u] = 0x40u; // mode 6
        }
        w = w > 1u ? w >> 1 : 1u;
        h = h > 1u ? h >> 1 : 1u;
    }
    return payload;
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

void TestCompressedDdsParser()
{
    // DX10 BC7 8x8 with 2 mips (8x8 = 4 blocks = 64B; 4x4 = 16B).
    {
        Bytes payload = MakeCompressedPayload(DdsCompressedFormat::Bc7, 8, 8, 2);
        CHECK(payload.b.size() == 80u);
        const Bytes dds = BuildDds(true, 0x30315844u, 98u, 8, 8, 2, payload);
        CompressedDdsImage image;
        std::string error;
        CHECK(ParseCompressedDds(dds.b.data(), dds.b.size(), image, error));
        CHECK(image.format == DdsCompressedFormat::Bc7);
        CHECK(image.width == 8u && image.height == 8u && image.mipCount == 2u && !image.srgb);
        CHECK(image.mips.size() == 2u);
        if (image.mips.size() == 2u) {
            CHECK(image.mips[0].width == 8u && image.mips[0].height == 8u);
            CHECK(image.mips[0].dataOffset == 148u && image.mips[0].dataSize == 64u);
            CHECK(image.mips[1].width == 4u && image.mips[1].height == 4u);
            CHECK(image.mips[1].dataOffset == 212u && image.mips[1].dataSize == 16u);
        }

        // SRGB variant maps to BC7 too and preserves the sRGB flag.
        Bytes payload99 = MakeCompressedPayload(DdsCompressedFormat::Bc7, 4, 4, 1);
        const Bytes dds99 = BuildDds(true, 0x30315844u, 99u, 4, 4, 1, payload99);
        CompressedDdsImage srgb;
        error.clear();
        CHECK(ParseCompressedDds(dds99.b.data(), dds99.b.size(), srgb, error));
        CHECK(srgb.format == DdsCompressedFormat::Bc7 && srgb.srgb);

        // Truncated payload rejected.
        Bytes truncated = dds;
        truncated.b.pop_back();
        error.clear();
        CHECK(!ParseCompressedDds(truncated.b.data(), truncated.b.size(), image, error));
        CHECK(error.find("truncated") != std::string::npos);

        // Malformed BC7 block (mode byte 0) rejected.
        Bytes malformedPayload = MakeCompressedPayload(DdsCompressedFormat::Bc7, 4, 4, 1, false);
        const Bytes malformed = BuildDds(true, 0x30315844u, 98u, 4, 4, 1, malformedPayload);
        error.clear();
        CHECK(!ParseCompressedDds(malformed.b.data(), malformed.b.size(), image, error));
        CHECK(error.find("BC7") != std::string::npos);

        // Truncated DX10 extension header rejected.
        const Bytes shortHeader = BuildDds(true, 0x30315844u, 98u, 4, 4, 1, payload99);
        error.clear();
        CHECK(!ParseCompressedDds(shortHeader.b.data(), 144, image, error));
        CHECK(error.find("truncated") != std::string::npos);

        // Invalid mip count rejected.
        Bytes badMips = BuildDds(true, 0x30315844u, 98u, 4, 4, 32, payload99);
        error.clear();
        CHECK(!ParseCompressedDds(badMips.b.data(), badMips.b.size(), image, error));
        CHECK(error.find("mip count") != std::string::npos);
    }

    // Legacy fourCC formats: DXT1/3/5 + ATI1/2, including a 3-level DXT1 chain.
    struct LegacyCase {
        const char *name;
        uint32_t fourCC;
        DdsCompressedFormat format;
        size_t blockBytes;
    };
    const LegacyCase legacy[] = {
        {"DXT1", 0x31545844u, DdsCompressedFormat::Bc1, 8u},
        {"DXT3", 0x33545844u, DdsCompressedFormat::Bc2, 16u},
        {"DXT5", 0x35545844u, DdsCompressedFormat::Bc3, 16u},
        {"ATI1", 0x31495441u, DdsCompressedFormat::Bc4, 8u},
        {"ATI2", 0x32495441u, DdsCompressedFormat::Bc5, 16u},
    };
    for (const LegacyCase &item : legacy) {
        const Bytes payload = MakeCompressedPayload(item.format, 4, 4, 1);
        const Bytes dds = BuildDds(false, item.fourCC, 0, 4, 4, 1, payload);
        CompressedDdsImage image;
        std::string error;
        const bool ok = ParseCompressedDds(dds.b.data(), dds.b.size(), image, error);
        CHECK(ok);
        if (!ok) {
            std::fprintf(stderr, "M30 legacy %s parse error: %s\n", item.name, error.c_str());
            continue;
        }
        CHECK(image.format == item.format);
        CHECK(image.width == 4u && image.height == 4u && image.mipCount == 1u);
        CHECK(image.mips.size() == 1u && image.mips[0].dataOffset == 128u &&
              image.mips[0].dataSize == item.blockBytes);
    }
    {
        Bytes payload = MakeCompressedPayload(DdsCompressedFormat::Bc1, 4, 4, 3);
        CHECK(payload.b.size() == 24u);
        const Bytes dds = BuildDds(false, 0x31545844u, 0, 4, 4, 3, payload);
        CompressedDdsImage image;
        std::string error;
        CHECK(ParseCompressedDds(dds.b.data(), dds.b.size(), image, error));
        CHECK(image.mips.size() == 3u);
        if (image.mips.size() == 3u) {
            CHECK(image.mips[0].dataOffset == 128u && image.mips[0].dataSize == 8u);
            CHECK(image.mips[1].dataOffset == 136u && image.mips[1].dataSize == 8u);
            CHECK(image.mips[2].dataOffset == 144u && image.mips[2].dataSize == 8u);
            CHECK(image.mips[2].width == 1u && image.mips[2].height == 1u);
        }
    }

    // DX10 BC5 (83) and non-compressed/unsupported rejection.
    {
        const Bytes payload = MakeCompressedPayload(DdsCompressedFormat::Bc5, 4, 4, 1);
        const Bytes dds = BuildDds(true, 0x30315844u, 83u, 4, 4, 1, payload);
        CompressedDdsImage image;
        std::string error;
        CHECK(ParseCompressedDds(dds.b.data(), dds.b.size(), image, error));
        CHECK(image.format == DdsCompressedFormat::Bc5 && image.mips.size() == 1u);

        Bytes tinyHeader;
        tinyHeader.Zeros(64);
        error.clear();
        CHECK(!ParseCompressedDds(tinyHeader.b.data(), tinyHeader.b.size(), image, error));
        CHECK(error.find("truncated") != std::string::npos);
    }

    // OPENCK_MAX_TEX_DIM parsing + mip level selection.
    CHECK(ParseMaxTextureDim(nullptr) == 0u);
    CHECK(ParseMaxTextureDim("") == 0u);
    CHECK(ParseMaxTextureDim("0") == 0u);
    CHECK(ParseMaxTextureDim("abc") == 0u);
    CHECK(ParseMaxTextureDim("-4") == 0u);
    CHECK(ParseMaxTextureDim("64") == 64u);
    CHECK(ParseMaxTextureDim(" 1024 ") == 1024u);
    CHECK(ParseMaxTextureDim("99999") == 16384u);
    {
        CompressedDdsImage largeImage;
        largeImage.width = 4096;
        largeImage.height = 4096;
        const uint32_t sides[] = {4096, 2048, 1024, 512, 256, 128, 64, 32, 16, 8, 4, 2, 1};
        for (uint32_t side : sides) {
            DdsCompressedMip mip;
            mip.width = side;
            mip.height = side;
            largeImage.mips.push_back(mip);
        }
        largeImage.mipCount = static_cast<uint32_t>(largeImage.mips.size());
        CHECK(SelectCompressedDdsMipStart(largeImage, 0u) == 0u);
        CHECK(SelectCompressedDdsMipStart(largeImage, 4096u) == 0u);
        CHECK(SelectCompressedDdsMipStart(largeImage, 2048u) == 1u);
        CHECK(SelectCompressedDdsMipStart(largeImage, 1024u) == 2u);
        CHECK(SelectCompressedDdsMipStart(largeImage, 256u) == 4u);
        CHECK(SelectCompressedDdsMipStart(largeImage, 16u) == 8u);
        CHECK(SelectCompressedDdsMipStart(largeImage, 1u) == 12u);
    }

    // Uncompressed RGBA fallback downsample cap (8x8 quadrants -> 4x4 averages).
    {
        RgbaImage rgba;
        rgba.width = 8;
        rgba.height = 8;
        rgba.pixels.assign(8u * 8u * 4u, 0u);
        for (uint32_t y = 0; y < 8; ++y) {
            for (uint32_t x = 0; x < 8; ++x) {
                uint8_t *p = &rgba.pixels[(size_t(y) * 8u + x) * 4u];
                const bool right = x >= 4u;
                const bool bottom = y >= 4u;
                p[0] = right ? 200u : 40u;
                p[1] = bottom ? 120u : 20u;
                p[2] = static_cast<uint8_t>(x * 16u);
                p[3] = 255u;
            }
        }
        DownsampleRgbaImage(rgba, 0u);
        CHECK(rgba.width == 8u && rgba.height == 8u);
        DownsampleRgbaImage(rgba, 4u);
        CHECK(rgba.width == 4u && rgba.height == 4u && rgba.pixels.size() == 64u);
        if (rgba.pixels.size() == 64u) {
            // Top-left 4x4 output averages top-left 2x2 source region.
            CHECK(rgba.pixels[0] == 40u && rgba.pixels[1] == 20u && rgba.pixels[3] == 255u);
            // Top-right output averages x=4..5 -> red 200, green 20.
            CHECK(rgba.pixels[3 * 4u + 0u] == 200u && rgba.pixels[3 * 4u + 1u] == 20u);
            // Bottom-left output -> red 40, green 120.
            CHECK(rgba.pixels[12 * 4u + 0u] == 40u && rgba.pixels[12 * 4u + 1u] == 120u);
        }
        const Bytes validBc7 = BuildDds(true, 0x30315844u, 98u, 4, 4, 1,
                                        MakeCompressedPayload(DdsCompressedFormat::Bc7, 4, 4, 1));
        RgbaImage decoded;
        std::string decodeError;
        CHECK(DecodeTextureMemory(validBc7.b.data(), validBc7.b.size(), decoded, decodeError));
        CHECK(decoded.width == 4u && decoded.height == 4u && decoded.pixels.size() == 64u);
    }

    std::printf("M30 DDS parser: DX10 BC7/BC5 + legacy DXT1/3/5/ATI1/2 mips ok, max_tex_dim skip=ok, "
                "truncated/malformed rejected\n");
}

void TestViewSettings()
{
    volatile int expectedDefaultLod = 3;
    CHECK(kDefaultLodRadius == expectedDefaultLod);
    CHECK(ClampLodRadius(-1) == 0 && ClampLodRadius(3) == 3 && ClampLodRadius(99) == 8);
    CHECK(ClampViewDistanceMeters(50.0f) == kMinViewDistanceMeters);
    CHECK(ClampViewDistanceMeters(900.0f) == kMaxViewDistanceMeters);
    CHECK(ClampViewDistanceMeters(350.0f) == 350.0f);
    CHECK(ClampViewDistanceMeters(std::nanf("")) == kDefaultViewDistanceMeters);
    CHECK(ClampFogEndScale(0.1f) == kMinFogEndScale);
    CHECK(ClampFogEndScale(9.0f) == kMaxFogEndScale);
    CHECK(ClampFogEndScale(1.5f) == 1.5f);
    CHECK(ClampFogEndScale(std::nanf("")) == 1.0f);

    float start = 0.0f, end = 0.0f;
    ApplyViewDistanceFog(10.0f, 50.0f, 1.0f, 200.0f, start, end);
    CHECK(start == 10.0f && end == 50.0f);
    ApplyViewDistanceFog(10.0f, 50.0f, 1.5f, 200.0f, start, end);
    CHECK(start == 10.0f && end == 75.0f);
    ApplyViewDistanceFog(10.0f, 300.0f, 1.0f, 100.0f, start, end);
    CHECK(start == 10.0f && end == 100.0f); // clamped to far plane
    ApplyViewDistanceFog(80.0f, 100.0f, 0.25f, 200.0f, start, end);
    CHECK(std::fabs(end - 25.0f) < 1.0e-4f);
    CHECK(start >= 0.0f && start < end);
    ApplyViewDistanceFog(10.0f, 50.0f, 1.0f, 50.0f, start, end);
    CHECK(start == 10.0f && end == 50.0f);
    ApplyViewDistanceFog(10.0f, 300.0f, 1.0f, 50.0f, start, end);
    CHECK(end == kMinViewDistanceMeters); // far plane clamped to 100m

    // Dynamic LOD radius update on a lightweight synthetic world (empty ESM).
    {
        GameWorld world;
        world.cell.exterior = true;
        world.cell.gridX = 0;
        world.cell.gridY = 0;
        bool changed = true;
        std::string error;
        CHECK(SetWorldLodRadius(world, 3, changed, error) && !changed);
        CHECK(SetWorldLodRadius(world, 2, changed, error) && changed && world.lodRadius == 2);
        CHECK(SetWorldLodRadius(world, 99, changed, error) && changed && world.lodRadius == 8);
        CHECK(SetWorldLodRadius(world, -7, changed, error) && changed && world.lodRadius == 0);
        world.cell.exterior = false;
        CHECK(SetWorldLodRadius(world, 4, changed, error) && changed && world.lodRadius == 4);
        CHECK(world.LodTerrainCount() == 0u);
    }

    std::printf("M30 view settings: lod=0..8 view=100..600m fog=0.25..2x mapping ok, "
                "SetWorldLodRadius dynamic/clamped ok\n");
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
        ("openck_m30_proc_" + std::to_string(GetCurrentProcessId()) + "_" + std::to_string(serial) + ".log");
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
    if (in) {
        output.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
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
    const std::string env = EnvString("OPENCK_TEST_SKYRIM_ESM");
    if (!env.empty()) {
        const std::filesystem::path path = std::filesystem::u8path(env);
        if (std::filesystem::is_regular_file(path, ec))
            return path.u8string();
    }
    const std::filesystem::path fixed = std::filesystem::u8path(
        "C:\\XboxGames\\The Elder Scrolls V- Skyrim Special Edition (PC)\\Content\\Data\\Skyrim.esm");
    if (std::filesystem::is_regular_file(fixed, ec))
        return fixed.u8string();
    return {};
}

void TestLiveRiverwood(const std::filesystem::path &engineExe)
{
    std::error_code ec;
    if (engineExe.empty() || !std::filesystem::is_regular_file(engineExe, ec)) {
        std::printf("M30 live Riverwood: skipped (openck_engine.exe not found)\n");
        return;
    }
    const std::string esm = FindSkyrimEsm();
    if (esm.empty()) {
        std::printf("M30 live Riverwood: skipped (Skyrim.esm not found)\n");
        return;
    }
#ifdef _WIN32
    const unsigned long pid = GetCurrentProcessId();
#else
    const unsigned long pid = 0;
#endif
    const std::filesystem::path tempDir =
        std::filesystem::temp_directory_path(ec) / ("openck_m30_test_" + std::to_string(pid));
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);
    const std::filesystem::path shotPath = tempDir / "m30_riverwood.ppm";

    const uint64_t baselineCacheBytes = 4481198684ull; // M29 Riverwood uncompressed RGBA cache
    const double baselineWorkingSetMb = 5457.6;

    std::string command = "\"" + engineExe.u8string() + "\" --game \"" + esm +
                          "\" --cell Riverwood --screenshot \"" + shotPath.u8string() + "\"";
    std::string output;
    int exitCode = -1;
    const bool ran = RunCommandCapture(command, output, exitCode);
    CHECK(ran);
    CHECK(exitCode == 0);
    CHECK(std::filesystem::is_regular_file(shotPath, ec));
    if (exitCode != 0) {
        std::fprintf(stderr, "M30 live Riverwood command: %s\n", command.c_str());
        std::fprintf(stderr, "M30 live Riverwood screenshot output:\n%s\n", output.c_str());
    }

    unsigned long long resident = 0, cacheBytes = 0, evicted = 0;
    unsigned long long compressedUploads = 0, compressedBytes = 0;
    double workingSetMb = 0.0;
    const size_t cachePos = output.find("texture cache:");
    if (cachePos != std::string::npos) {
        std::sscanf(output.c_str() + cachePos, "texture cache: resident=%llu bytes=%llu evicted=%llu", &resident,
                    &cacheBytes, &evicted);
    }
    const size_t uploadPos = output.find("texture uploads:");
    if (uploadPos != std::string::npos) {
        std::sscanf(output.c_str() + uploadPos, "texture uploads: compressed=%llu compressed_bytes=%llu",
                    &compressedUploads, &compressedBytes);
    }
    const size_t memPos = output.find("memory: working_set_mb=");
    if (memPos != std::string::npos)
        std::sscanf(output.c_str() + memPos, "memory: working_set_mb=%lf", &workingSetMb);

    CHECK(resident > 0u);
    CHECK(cacheBytes > 0u);
    CHECK(cacheBytes < baselineCacheBytes);
    CHECK(compressedUploads > 0u);
    CHECK(workingSetMb > 0.0 && workingSetMb < baselineWorkingSetMb);
    std::printf("M30 live Riverwood: cache_before_bytes=%llu cache_after_bytes=%llu ratio=%.2fx "
                "compressed_uploads=%llu compressed_bytes=%llu resident=%llu evicted=%llu "
                "working_set_before_mb=%.1f working_set_after_mb=%.1f\n",
                static_cast<unsigned long long>(baselineCacheBytes), cacheBytes,
                double(baselineCacheBytes) / double(std::max<unsigned long long>(1u, cacheBytes)),
                compressedUploads, compressedBytes, resident, evicted, baselineWorkingSetMb, workingSetMb);

    // Conditional live travel benchmark: load/unload/reload Riverwood in one GL session.
    const std::string travelCmd = "\"" + engineExe.u8string() + "\" --game \"" + esm +
                                  "\" --cell Riverwood --travel-benchmark \"Riverwood,Riverwood\"";
    std::string travelOut;
    int travelExit = -1;
    const bool travelRan = RunCommandCapture(travelCmd, travelOut, travelExit);
    CHECK(travelRan);
    CHECK(travelExit == 0);
    const size_t summaryPos = travelOut.find("travel-benchmark summary:");
    unsigned long long evictedTotal = 0;
    double peakWorkingSetMb = 0.0;
    int passSeen = 0;
    if (summaryPos != std::string::npos) {
        std::sscanf(travelOut.c_str() + summaryPos,
                    "travel-benchmark summary: cells=%*u transitions=%*u evicted_total=%llu peak_working_set_mb=%lf "
                    "result=%*s",
                    &evictedTotal, &peakWorkingSetMb);
        passSeen = travelOut.find("result=PASS", summaryPos) != std::string::npos ? 1 : 0;
    }
    CHECK(summaryPos != std::string::npos);
    CHECK(passSeen == 1);
    CHECK(evictedTotal > 0u);
    CHECK(peakWorkingSetMb > 0.0);
    CHECK(peakWorkingSetMb < baselineWorkingSetMb);
    std::printf("M30 live Riverwood travel: evicted_total=%llu peak_working_set_mb=%.1f "
                "baseline_screenshot_mb=%.1f result=%s\n",
                evictedTotal, peakWorkingSetMb, baselineWorkingSetMb, passSeen ? "PASS" : "FAIL");
    std::filesystem::remove_all(tempDir, ec);
}

} // namespace

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::filesystem::path selfDir =
        argc > 0 ? std::filesystem::absolute(std::filesystem::u8path(argv[0])).parent_path()
                 : std::filesystem::current_path();
    TestCompressedDdsParser();
    PhysicsWorld::InitializeJolt();
    TestViewSettings();
    CHECK(PhysicsWorld::LeakedBodyCount() == 0u);
    PhysicsWorld::ShutdownJolt();
    TestLiveRiverwood(selfDir / "openck_engine.exe");

    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
