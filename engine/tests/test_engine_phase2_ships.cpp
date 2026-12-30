// Phase 2 tests: GBFM/PKIN parsing, BUO4 blueprint, PRPS stats aggregation, SHWB weapon groups,
// and optional retail Starfield.esm Frontier assertion.
#include "game/SpaceshipSystem.hpp"
#include "io/EsmReader.hpp"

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

struct Bytes {
    std::vector<uint8_t> b;
    void Str(const char *s, size_t n) { b.insert(b.end(), s, s + n); }
    void Tag(const char *s) { Str(s, 4); }
    void U8(uint8_t v) { b.push_back(v); }
    void U16(uint16_t v) { b.push_back(uint8_t(v & 0xff)); b.push_back(uint8_t(v >> 8)); }
    void U32(uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(uint8_t((v >> (8 * i)) & 0xff)); }
    void I32(int32_t v) { U32(uint32_t(v)); }
    void F32(float v) { uint32_t u; std::memcpy(&u, &v, 4); U32(u); }
    void Append(const Bytes &o) { b.insert(b.end(), o.b.begin(), o.b.end()); }
    void ZString(const std::string &s) { b.insert(b.end(), s.begin(), s.end()); U8(0); }
};

Bytes MakeSub(const char *tag, const Bytes &body) {
    Bytes out;
    out.Tag(tag);
    out.U16(uint16_t(body.b.size()));
    out.Append(body);
    return out;
}
Bytes MakeSubStr(const char *tag, const std::string &s) {
    Bytes body;
    body.ZString(s);
    return MakeSub(tag, body);
}
Bytes MakeSubU32(const char *tag, uint32_t v) {
    Bytes body;
    body.U32(v);
    return MakeSub(tag, body);
}
Bytes MakeSubF32(const char *tag, float v) {
    Bytes body;
    body.F32(v);
    return MakeSub(tag, body);
}
Bytes MakeRecord(const char *type, uint32_t formId, uint32_t flags, const Bytes &payload) {
    Bytes out;
    out.Tag(type);
    out.U32(uint32_t(payload.b.size()));
    out.U32(flags);
    out.U32(formId);
    out.U32(0);
    out.U16(556);
    out.U16(0);
    out.Append(payload);
    return out;
}

Bytes BuildSyntheticEsm() {
    // Header: HEDR (version 0.96, count 0, next object id 0x800), formVersion 556 (Starfield).
    Bytes hedr;
    hedr.F32(0.96f);
    hedr.U32(0);
    hedr.U32(0x800);
    Bytes headerPayload = MakeSub("HEDR", hedr);
    Bytes tes4 = MakeRecord("TES4", 0, 0, headerPayload);

    // AVIF objects for stat mapping.
    auto avif = [](const std::string &edid, uint32_t fid) {
        Bytes p;
        p.Append(MakeSubStr("EDID", edid));
        return MakeRecord("AVIF", fid, 0, p);
    };
    // Module 0x200: mass 8, health 5, engine thrust 3500; linked to exterior PKIN 0x300 and interior 0x301.
    Bytes mod;
    mod.Append(MakeSubStr("EDID", "SMS_TestModule"));
    mod.Append(MakeSub("PRPS", [] {
        Bytes p;
        // Health (0x2d4) = 5, Mass (0xacdb) = 8, Force = 3500
        p.U32(0x2d4); p.F32(5.0f); p.U32(0);
        p.U32(0xacdb); p.F32(8.0f); p.U32(0);
        p.U32(0x1234); p.F32(3500.0f); p.U32(0);
        return p;
    }()));
    mod.Append(MakeSubU32("FLKW", 0x662f));
    mod.Append(MakeSubU32("FLFM", 0x300));
    mod.Append(MakeSubU32("FLKW", 0x55e9));
    mod.Append(MakeSubU32("FLFM", 0x301));

    // Template 0x100: 2 BUO4 entries + SHWB [1, 0, 0].
    Bytes buo4;
    auto entry = [&](uint32_t fid, float x, float y, float z, uint32_t idx) {
        buo4.U32(fid); buo4.U32(0);
        buo4.F32(x); buo4.F32(y); buo4.F32(z);
        buo4.F32(0); buo4.F32(0); buo4.F32(0);
        buo4.U32(idx);
    };
    entry(0x200, -0.77f, 11.21f, 0.0f, 0); // cockpit/nose (+Y game)
    entry(0x200, -0.77f, -12.79f, 0.0f, 1); // engine/stern
    Bytes tpl;
    tpl.Append(MakeSubStr("EDID", "Test_Ship_Template"));
    tpl.Append(MakeSub("BUO4", buo4));
    Bytes shwb;
    shwb.U32(1); shwb.U32(0); shwb.U32(0);
    tpl.Append(MakeSub("SHWB", shwb));
    tpl.Append(MakeSubU32("HULL", 0x123));

    // PKIN 0x300 -> cell 0x400; 0x301 -> cell 0x401.
    auto pkin = [](const std::string &edid, uint32_t fid, uint32_t cell) {
        Bytes p;
        p.Append(MakeSubStr("EDID", edid));
        p.Append(MakeSubU32("CNAM", cell));
        return MakeRecord("PKIN", fid, 0, p);
    };

    Bytes objects;
    objects.Append(avif("Health", 0x2d4));
    objects.Append(avif("SpaceshipPartMass", 0xacdb));
    objects.Append(avif("SpaceshipThrusterPartForce", 0x1234));
    objects.Append(MakeRecord("GBFM", 0x200, 0, mod));
    objects.Append(MakeRecord("GBFM", 0x100, 0, tpl));
    objects.Append(pkin("ShipPI_Ext", 0x300, 0x400));
    objects.Append(pkin("ShipPI_Int", 0x301, 0x401));

    Bytes group;
    group.Tag("GRUP");
    group.U32(uint32_t(24 + objects.b.size()));
    group.Tag("GBFM");
    group.I32(0);
    group.U32(0); group.U32(0);
    group.Append(objects);

    // Minimal interior CELL so the loader accepts the plugin.
    Bytes cellPayload;
    cellPayload.Append(MakeSubStr("EDID", "TestCell"));
    Bytes cellData;
    cellData.U8(0);
    cellPayload.Append(MakeSub("DATA", cellData));
    Bytes cellRec = MakeRecord("CELL", 0x900, 0, cellPayload);
    Bytes cellGroup;
    cellGroup.Tag("GRUP");
    cellGroup.U32(uint32_t(24 + cellRec.b.size()));
    cellGroup.Tag("CELL");
    cellGroup.I32(0);
    cellGroup.U32(0); cellGroup.U32(0);
    cellGroup.Append(cellRec);

    Bytes out;
    out.Append(tes4);
    out.Append(group);
    out.Append(cellGroup);
    return out;
}

} // namespace

int main() {
    const Bytes esm = BuildSyntheticEsm();
    EsmPlugin plugin;
    std::string err;
    const bool parsed = EsmReader::Parse(esm.b.data(), esm.b.size(), plugin, err);
    CHECK(parsed);
    if (!parsed)
        std::fprintf(stderr, "synthetic ESM parse error: %s\n", err.c_str());

    const EsmObject *tpl = plugin.FindObject(0x100);
    CHECK(tpl != nullptr && tpl->spaceship.present);
    if (tpl != nullptr) {
        CHECK(tpl->spaceship.buo4.size() == 72u);
        CHECK(tpl->spaceship.hasShwb && tpl->spaceship.shwb[0] == 1 && tpl->spaceship.shwb[1] == 0);
    }
    const EsmObject *pk = plugin.FindObject(0x300);
    CHECK(pk != nullptr && pk->packIn.present && pk->packIn.cellFormId == 0x400);

    AssembledSpaceship ship;
    err.clear();
    CHECK(AssembleSpaceship(plugin, 0x100, ship, err));
    CHECK(ship.modules.size() == 2);
    CHECK(ship.stats.moduleCount == 2);
    CHECK(ship.stats.mass > 15.9f && ship.stats.mass < 16.1f); // 8 + 8
    CHECK(ship.stats.hullHealth > 9.9f && ship.stats.hullHealth < 10.1f);
    CHECK(ship.stats.engineThrust > 6999.0f);
    if (ship.modules.size() == 2) {
        CHECK(ship.modules[0].exteriorCell == 0x400);
        CHECK(ship.modules[0].interiorCell == 0x401);
        // Game +Y nose -> engine -Z; game -Y stern -> engine +Z.
        CHECK(ship.modules[0].enginePosition.z < -10.0f);
        CHECK(ship.modules[1].enginePosition.z > 10.0f);
        CHECK(ship.weapons[0].moduleFormId == ship.modules[1].formId);
    }

    // Malformed BUO4 is rejected.
    std::vector<SpaceshipBlueprintEntry> bad;
    CHECK(!ParseSpaceshipBuo4(std::vector<uint8_t>(35u, 0u), bad));
    CHECK(ParseSpaceshipBuo4(std::vector<uint8_t>(36u, 0u), bad) && bad.size() == 1);

    // Missing template is rejected with an error.
    AssembledSpaceship missing;
    err.clear();
    CHECK(!AssembleSpaceship(plugin, 0x9999, missing, err));
    CHECK(!err.empty());

    // Optional retail Starfield.esm assertion.
    const std::filesystem::path retail = "F:/XboxGames/Starfield/Content/Data/Starfield.esm";
    if (std::filesystem::exists(retail)) {
        EsmPlugin realPlugin;
        std::string rerr;
        std::printf("Loading retail Starfield.esm for Frontier assertion...\n");
        std::fflush(stdout);
        if (EsmReader::LoadFile(retail.u8string(), realPlugin, rerr)) {
            AssembledSpaceship frontier;
            rerr.clear();
            CHECK(AssembleSpaceship(realPlugin, 0x0000b730u, frontier, rerr));
            CHECK(frontier.modules.size() == 20u);
            CHECK(frontier.shwb[0] == 11u && frontier.shwb[1] == 10u && frontier.shwb[2] == 16u);
            int extModules = 0, intModules = 0;
            for (const SpaceshipModuleInfo &m : frontier.modules) {
                if (m.exteriorCell != 0) ++extModules;
                if (m.interiorCell != 0) ++intModules;
            }
            CHECK(extModules > 0 && intModules > 0);
            CHECK(frontier.stats.mass > 0.0f);
            CHECK(frontier.stats.hullHealth > 0.0f);
            CHECK(frontier.stats.crewSlots > 0.0f);
            std::printf("Retail Frontier: modules=%zu ext=%d int=%d mass=%.0f hull=%.0f crew=%.0f thrust=%.0f "
                        "reactor=%.0f shield=%.0f cargo=%.0f fuel=%.0f shwb=[%u,%u,%u]\n",
                        frontier.modules.size(), extModules, intModules, frontier.stats.mass,
                        frontier.stats.hullHealth, frontier.stats.crewSlots, frontier.stats.engineThrust,
                        frontier.stats.reactorPower, frontier.stats.shieldCapacity, frontier.stats.cargoCapacity,
                        frontier.stats.fuel, frontier.shwb[0], frontier.shwb[1], frontier.shwb[2]);
        } else {
            std::printf("Retail Starfield.esm load skipped: %s\n", rerr.c_str());
        }
    }

    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
