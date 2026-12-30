// Phase 1 tests: TES4 light/medium flags, plugin load-order discovery, missing-master
// rejection, and BTD LOD4/LOD block wiring.
#include "io/BtdReader.hpp"
#include "io/EsmReader.hpp"

#include <zlib.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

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

std::vector<uint8_t> MakeMinimalTes4(uint32_t flags, const std::string &mast = std::string())
{
    std::vector<uint8_t> payload;
    if (!mast.empty()) {
        payload.insert(payload.end(), {'M', 'A', 'S', 'T'});
        const uint16_t len = static_cast<uint16_t>(mast.size() + 1);
        payload.push_back(uint8_t(len & 0xff));
        payload.push_back(uint8_t(len >> 8));
        for (char c : mast) payload.push_back(static_cast<uint8_t>(c));
        payload.push_back(0);
    }
    std::vector<uint8_t> out;
    auto str = [&](const char *t) { for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(t[i])); };
    auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xff)); };
    auto u16 = [&](uint16_t v) { out.push_back(static_cast<uint8_t>(v & 0xff)); out.push_back(static_cast<uint8_t>(v >> 8)); };
    str("TES4");
    u32(static_cast<uint32_t>(payload.size()));
    u32(flags);
    u32(0);
    u32(0);
    u16(0);
    u16(0);
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

bool WriteFile(const std::filesystem::path &p, const std::vector<uint8_t> &bytes)
{
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary);
    if (!f) return false;
    if (!bytes.empty()) f.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return f.good();
}

bool WriteText(const std::filesystem::path &p, const std::string &text)
{
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream f(p);
    if (!f) return false;
    f << text;
    return f.good();
}

void PushU32(std::vector<uint8_t> &b, uint32_t v)
{
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xff));
}
void PushI32(std::vector<uint8_t> &b, int32_t v) { PushU32(b, static_cast<uint32_t>(v)); }
void PushF32(std::vector<uint8_t> &b, float v)
{
    uint32_t u = 0;
    static_assert(sizeof(u) == sizeof(v), "float size");
    std::memcpy(&u, &v, 4);
    PushU32(b, u);
}

} // namespace

int main()
{
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() / "openck_phase1_tests";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);

    // --- Item 3: TES4 header flag probes ---
    {
        const auto lightFlag = root / "lightflag.esp";
        CHECK(WriteFile(lightFlag, MakeMinimalTes4(0x200u)));
        CHECK(EsmReader::IsLightPlugin(lightFlag.u8string()));
        CHECK(!EsmReader::IsMediumMasterPlugin(lightFlag.u8string()));

        const auto mediumFlag = root / "mediumflag.esp";
        CHECK(WriteFile(mediumFlag, MakeMinimalTes4(0x400u)));
        CHECK(!EsmReader::IsLightPlugin(mediumFlag.u8string()));
        CHECK(EsmReader::IsMediumMasterPlugin(mediumFlag.u8string()));

        const auto plain = root / "plain.esp";
        CHECK(WriteFile(plain, MakeMinimalTes4(0x1u)));
        CHECK(!EsmReader::IsLightPlugin(plain.u8string()));
        CHECK(!EsmReader::IsMediumMasterPlugin(plain.u8string()));
    }

    // --- Item 3: plugins.txt / loadorder.txt / .ccc discovery ---
    {
        const auto dataDir = root / "loadorder";
        CHECK(WriteText(dataDir / "plugins.txt",
                        "# comment line\n"
                        "*Alpha.esp\n"
                        "Disabled.esp\n"
                        "*Gamma.esl\n"
                        "\n"));
        CHECK(WriteText(dataDir / "loadorder.txt", "# order\nGamma.esl\nAlpha.esp\n"));
        CHECK(WriteText(dataDir / "Skyrim.ccc", "# creation club\nBeta.esp\n"));
        CHECK(WriteFile(dataDir / "Alpha.esp", MakeMinimalTes4(0x1u)));
        CHECK(WriteFile(dataDir / "Disabled.esp", MakeMinimalTes4(0x1u)));
        CHECK(WriteFile(dataDir / "Gamma.esl", MakeMinimalTes4(0x200u)));
        CHECK(WriteFile(dataDir / "Beta.esp", MakeMinimalTes4(0x1u)));

        std::vector<std::string> order;
        std::string err;
        CHECK(EsmReader::DiscoverLoadOrder(dataDir.u8string(), order, &err));
        CHECK(order.size() == 3);
        auto baseName = [](const std::string &p) {
            return std::filesystem::u8path(p).filename().u8string();
        };
        if (order.size() == 3) {
            CHECK(baseName(order[0]) == "Gamma.esl");
            CHECK(baseName(order[1]) == "Alpha.esp");
            CHECK(baseName(order[2]) == "Beta.esp");
        }
    }

    // --- Item 3: missing required master is rejected with a clear error ---
    {
        const auto plugin = root / "needs_missing.esp";
        CHECK(WriteFile(plugin, MakeMinimalTes4(0x1u, "Missing.esm")));
        EsmPlugin out;
        std::string err;
        CHECK(!EsmReader::LoadWithOverlay(plugin.u8string(), {}, root.u8string(), out, err));
        CHECK(err.find("not found") != std::string::npos);
    }

    // --- Item 5: BTDB LOD4 maps + LOD1 block decompression ---
    {
        std::vector<uint8_t> btd;
        auto raw = [&](const char *s, size_t n) { btd.insert(btd.end(), s, s + n); };
        raw("BTDB", 4);
        PushU32(btd, 6u);       // version
        PushF32(btd, 0.0f);     // minHeight
        PushF32(btd, 100.0f);   // maxHeight
        PushU32(btd, 256u);     // resX (2x2 cells)
        PushU32(btd, 256u);     // resY
        PushI32(btd, 0);        // Starfield sentinel
        PushI32(btd, 0);
        PushI32(btd, 0);
        PushI32(btd, 0);
        PushU32(btd, 1u);       // ltexCount
        PushU32(btd, 0x101u);
        constexpr size_t cellCount = 4u;
        btd.resize(btd.size() + cellCount * 8u, 0u); // cell min/max
        btd.resize(btd.size() + cellCount * 32u, 0xFFu); // quad ltex
        const size_t lod4HOff = btd.size();
        btd.resize(btd.size() + cellCount * 128u, 0u);
        btd[lod4HOff + 0u] = 0x34u;
        btd[lod4HOff + 1u] = 0x12u; // 0x1234
        const size_t lod4TOff = btd.size();
        btd.resize(btd.size() + cellCount * 128u, 0u);
        btd[lod4TOff + 0u] = 0x78u;
        btd[lod4TOff + 1u] = 0x56u; // 0x5678
        // LOD1 compressed block: 64x64 samples (height u16 + texture u16) = 16384 bytes.
        std::vector<uint8_t> lod1Raw(16384u, 0u);
        lod1Raw[0] = 0xFFu;
        lod1Raw[1] = 0xFFu; // height 65535 -> maxHeight 100.0
        lod1Raw[8192u] = 0x03u; // texture 3
        uLongf compBound = compressBound(static_cast<uLong>(lod1Raw.size()));
        std::vector<uint8_t> comp(compBound);
        CHECK(compress(comp.data(), &compBound, lod1Raw.data(), static_cast<uLong>(lod1Raw.size())) == Z_OK);
        comp.resize(compBound);
        // LOD3 (1), LOD2 (1), LOD1 (1) tables.
        btd.resize(btd.size() + 2u * 8u, 0u); // LOD3, LOD2 empty
        PushU32(btd, 0u);                    // LOD1 relOffs
        PushU32(btd, static_cast<uint32_t>(comp.size()));
        btd.resize(btd.size() + cellCount * 8u, 0u); // LOD0 table empty
        btd.insert(btd.end(), comp.begin(), comp.end());

        BtdReader reader;
        std::string err;
        CHECK(reader.LoadMemory(btd.data(), btd.size(), &err));
        std::vector<uint16_t> lod4H, lod4T;
        CHECK(reader.LoadLod4Maps(lod4H, lod4T, &err));
        CHECK(lod4H.size() == cellCount * 64u);
        CHECK(lod4H[0] == 0x1234u && lod4T[0] == 0x5678u);

        std::vector<uint8_t> lod1Out;
        CHECK(reader.LoadLodBlockRaw(1u, 0u, 0u, lod1Out, &err));
        CHECK(lod1Out.size() == 16384u);
        CHECK(lod1Out.size() >= 2u && lod1Out[0] == 0xFFu && lod1Out[1] == 0xFFu);

        // Boundary/error cases: out-of-range level, out-of-range block, empty LOD0 block.
        std::vector<uint8_t> bad;
        CHECK(!reader.LoadLodBlockRaw(0u, 0u, 0u, bad, &err));
        CHECK(!reader.LoadLodBlockRaw(4u, 0u, 0u, bad, &err));
        CHECK(!reader.LoadLodBlockRaw(1u, 5u, 5u, bad, &err));
        CHECK(!reader.LoadLodBlockRaw(0u, 0u, 0u, bad, &err)); // LOD0 handled elsewhere

        // Truncated BTDB is rejected cleanly.
        BtdReader truncated;
        std::string terr;
        CHECK(!truncated.LoadMemory(btd.data(), 32u, &terr));
        CHECK(!terr.empty());

        BtdReader unloaded;
        std::vector<uint16_t> uh, ut;
        CHECK(!unloaded.LoadLod4Maps(uh, ut, &err));
    }

    std::filesystem::remove_all(root, ec);
    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
