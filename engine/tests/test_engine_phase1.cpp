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
        CHECK(WriteFile(dataDir / "Disabled.esp", MakeMinimalTes4(0x0u)));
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

    // --- DiscoverLoadOrder: deterministic .ccc filename ordering (reverse-created files) ---
    {
        const auto dir = root / "loadorder_ccc_order";
        CHECK(WriteText(dir / "plugins.txt", "*Base.esp\n"));
        CHECK(WriteFile(dir / "Base.esp", MakeMinimalTes4(0x1u)));
        CHECK(WriteFile(dir / "Alpha.esp", MakeMinimalTes4(0x0u)));
        CHECK(WriteFile(dir / "Zeta.esp", MakeMinimalTes4(0x0u)));
        // Created in reverse filename order: PluginB.ccc first, PluginA.ccc second.
        CHECK(WriteText(dir / "PluginB.ccc", "Zeta.esp\n"));
        CHECK(WriteText(dir / "PluginA.ccc", "Alpha.esp\n"));
        std::vector<std::string> order;
        std::string err;
        CHECK(EsmReader::DiscoverLoadOrder(dir.u8string(), order, &err));
        CHECK(order.size() == 3u);
        auto baseName = [](const std::string &p) {
            return std::filesystem::u8path(p).filename().u8string();
        };
        if (order.size() == 3u) {
            CHECK(baseName(order[0]) == "Base.esp");
            CHECK(baseName(order[1]) == "Alpha.esp"); // PluginA.ccc before PluginB.ccc
            CHECK(baseName(order[2]) == "Zeta.esp");
        }
    }

    // --- DiscoverLoadOrder: implicit masters, empty plugins.txt, pre-SE '*'less lists ---
    {
        auto hasBase = [](const std::vector<std::string> &order, const char *name) {
            for (const std::string &p : order)
                if (std::filesystem::u8path(p).filename().u8string() == name) return true;
            return false;
        };
        // Implicit .esm + header-master (0x01) survive omission from plugins.txt.
        const auto dir = root / "loadorder_implicit";
        CHECK(WriteText(dir / "plugins.txt", "# comment\n*Mod.esp\n"));
        CHECK(WriteFile(dir / "Base.esm", MakeMinimalTes4(0x0u)));
        CHECK(WriteFile(dir / "HeaderMaster.esp", MakeMinimalTes4(0x1u)));
        CHECK(WriteFile(dir / "Ignored.esp", MakeMinimalTes4(0x0u)));
        CHECK(WriteFile(dir / "Mod.esp", MakeMinimalTes4(0x0u)));
        std::vector<std::string> order;
        std::string err;
        CHECK(EsmReader::DiscoverLoadOrder(dir.u8string(), order, &err));
        CHECK(order.size() == 3);
        CHECK(hasBase(order, "Base.esm"));
        CHECK(hasBase(order, "HeaderMaster.esp"));
        CHECK(hasBase(order, "Mod.esp"));
        CHECK(!hasBase(order, "Ignored.esp"));

        // plugins.txt present but with zero enabled entries must NOT enable every plugin.
        const auto emptyDir = root / "loadorder_empty_plugins";
        CHECK(WriteText(emptyDir / "plugins.txt", "# no entries\n\n"));
        CHECK(WriteFile(emptyDir / "Base.esm", MakeMinimalTes4(0x0u)));
        CHECK(WriteFile(emptyDir / "Disabled.esp", MakeMinimalTes4(0x0u)));
        CHECK(EsmReader::DiscoverLoadOrder(emptyDir.u8string(), order, &err));
        CHECK(order.size() == 1);
        CHECK(hasBase(order, "Base.esm"));
        CHECK(!hasBase(order, "Disabled.esp"));

        // Pre-SE plugins.txt (no '*' prefixes): every listed line is enabled.
        const auto preSe = root / "loadorder_prese";
        CHECK(WriteText(preSe / "plugins.txt", "One.esp\nTwo.esp\n"));
        CHECK(WriteFile(preSe / "One.esp", MakeMinimalTes4(0x0u)));
        CHECK(WriteFile(preSe / "Two.esp", MakeMinimalTes4(0x0u)));
        CHECK(EsmReader::DiscoverLoadOrder(preSe.u8string(), order, &err));
        CHECK(order.size() == 2);
        CHECK(hasBase(order, "One.esp") && hasBase(order, "Two.esp"));

        // Missing data directory is an error.
        err.clear();
        CHECK(!EsmReader::DiscoverLoadOrder((root / "does_not_exist").u8string(), order, &err));
        CHECK(!err.empty());

        // Master cycle detection (A masters B, B masters A).
        const auto cycDir = root / "loadorder_cycle";
        CHECK(WriteText(cycDir / "plugins.txt", "*A.esp\n*B.esp\n"));
        CHECK(WriteFile(cycDir / "A.esp", MakeMinimalTes4(0x0u, "B.esp")));
        CHECK(WriteFile(cycDir / "B.esp", MakeMinimalTes4(0x0u, "A.esp")));
        err.clear();
        CHECK(!EsmReader::DiscoverLoadOrder(cycDir.u8string(), order, &err));
        CHECK(err.find("cycle") != std::string::npos);
    }

    // --- Overlay load-order slots: medium masters use 0xFD space, full cap 0x00..0xFC ---
    {
        EsmOverlaySlotState state;
        EsmOverlaySlotAssignment a;
        std::string err;
        CHECK(AllocateOverlayPluginSlot(state, 0x400u, false, a, err));
        CHECK(a.isMedium && !a.isLight && a.index == 0u);
        CHECK(state.nextFullSlot == 0u); // medium master did not consume a full slot
        CHECK(AllocateOverlayPluginSlot(state, 0x0u, false, a, err));
        CHECK(!a.isMedium && a.index == 0u);
        for (uint32_t i = 1; i < 253u; ++i) {
            CHECK(AllocateOverlayPluginSlot(state, 0x0u, false, a, err));
            CHECK(a.index == i);
        }
        err.clear();
        CHECK(!AllocateOverlayPluginSlot(state, 0x0u, false, a, err));
        CHECK(err.find("253") != std::string::npos);

        EsmOverlaySlotState mediumState;
        for (uint32_t i = 0; i < 256u; ++i) {
            CHECK(AllocateOverlayPluginSlot(mediumState, 0x400u, false, a, err));
            CHECK(a.isMedium && a.index == i);
        }
        CHECK(mediumState.nextFullSlot == 0u);
        err.clear();
        CHECK(!AllocateOverlayPluginSlot(mediumState, 0x400u, false, a, err));
        CHECK(err.find("256") != std::string::npos);

        EsmOverlaySlotState lightState;
        for (uint32_t i = 0; i < 4096u; ++i) {
            CHECK(AllocateOverlayPluginSlot(lightState, 0x200u, true, a, err));
            CHECK(a.isLight && a.index == i);
        }
        CHECK(!AllocateOverlayPluginSlot(lightState, 0x200u, true, a, err));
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
        CHECK(reader.LodBlockCacheCount() == 1u);
        std::vector<uint8_t> lod1Cached;
        CHECK(reader.LoadLodBlockRaw(1u, 0u, 0u, lod1Cached, &err));
        CHECK(lod1Cached == lod1Out);
        CHECK(reader.LodBlockCacheCount() == 1u); // second read served from decoded cache

        // LOD4 maps are a 2D global grid (cellCountX*8 x cellCountY*8), not contiguous 8x8 cells.
        CHECK(BtdLod4SampleIndex(0u, 0u, 0u, 0u, 8u, 2u) == 0u);
        CHECK(BtdLod4SampleIndex(1u, 0u, 3u, 2u, 8u, 2u) == (size_t(2) * 16u + 11u));
        CHECK(BtdLod4SampleIndex(0u, 1u, 0u, 1u, 8u, 2u) == size_t(9) * 16u);
        CHECK(BtdLod4SampleIndex(1u, 1u, 7u, 7u, 8u, 2u) == size_t(15) * 16u + 15u);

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
