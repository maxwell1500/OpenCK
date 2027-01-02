// Phase 5a/5b: Starfield ESM space data layer (STDT/PNDT/SUNP + GBFM SAIA) and StarMap projection/picking.
// Synthetic fixtures cover every parsed field plus optional retail checks via OPENCK_TEST_STARFIELD_ESM.
#include "game/StarMap.hpp"
#include "io/EsmReader.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

using namespace openck;

namespace {

int gChecks = 0;
int gFailures = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        ++gChecks;                                                                                                     \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                       \
            ++gFailures;                                                                                               \
        }                                                                                                              \
    } while (0)

struct Bytes {
    std::vector<uint8_t> b;
    void Str(const char *s, size_t n) { b.insert(b.end(), s, s + n); }
    void Tag(const char *s) { Str(s, 4); }
    void U8(uint8_t v) { b.push_back(v); }
    void U16(uint16_t v) { b.push_back(uint8_t(v & 0xff)); b.push_back(uint8_t(v >> 8)); }
    void U32(uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(uint8_t((v >> (8 * i)) & 0xff)); }
    void F32(float v) { uint32_t u; std::memcpy(&u, &v, 4); U32(u); }
    void Append(const Bytes &o) { b.insert(b.end(), o.b.begin(), o.b.end()); }
    void ZString(const std::string &s) { Str(s.data(), s.size()); U8(0); }
};

Bytes MakeSub(const char *tag, const Bytes &body)
{
    Bytes out;
    out.Tag(tag);
    out.U16(uint16_t(body.b.size()));
    out.Append(body);
    return out;
}

Bytes MakeSubStr(const char *tag, const std::string &s)
{
    Bytes body;
    body.ZString(s);
    return MakeSub(tag, body);
}

Bytes MakeSubU32(const char *tag, uint32_t v)
{
    Bytes body;
    body.U32(v);
    return MakeSub(tag, body);
}

Bytes MakeSubF32(const char *tag, float v)
{
    Bytes body;
    body.F32(v);
    return MakeSub(tag, body);
}

Bytes MakeRecord(const char *type, uint32_t formId, const Bytes &payload)
{
    Bytes out;
    out.Tag(type);
    out.U32(uint32_t(payload.b.size()));
    out.U32(0);
    out.U32(formId);
    out.U32(0);
    out.U16(556);
    out.U16(0);
    out.Append(payload);
    return out;
}

struct BethField {
    uint32_t name;
    uint32_t type;
    uint32_t flags;
};

Bytes BuildSunBlob(bool diff)
{
    std::vector<uint8_t> strt;
    auto add = [&](const char *s) -> uint32_t {
        const uint32_t off = uint32_t(strt.size());
        strt.insert(strt.end(), s, s + std::strlen(s) + 1u);
        return off;
    };
    const uint32_t sX4 = add("XMFLOAT4");
    const uint32_t sDusk = add("DawnDuskSettings");
    const uint32_t sNight = add("NightSettings");
    const uint32_t sRoot = add("BSGalaxy::BGSSunPresetForm");
    const uint32_t sx = add("x"), sy = add("y"), sz = add("z"), sw = add("w");
    const uint32_t sDc = add("DirectionalColor");
    const uint32_t sTs = add("TransitionStartAngle");
    const uint32_t sTe = add("TransitionEndAngle");
    const uint32_t sDi = add("DirectionalIlluminance");
    const uint32_t sGc = add("GlareColor");
    const uint32_t sPP = add("pParent");
    const uint32_t sSC = add("SunColor");
    const uint32_t sSI = add("SunIlluminance");
    const uint32_t sSG = add("SunGlareColor");
    const uint32_t sSdt = add("SunDiskTexture");
    const uint32_t sMin = add("SunDiskScreenSizeMin");
    const uint32_t sMax = add("SunDiskScreenSizeMax");
    const uint32_t sDD = add("DuskDawnPreset");
    const uint32_t sNP = add("NightPreset");

    constexpr uint32_t kFloat = 0xffffff11u;
    constexpr uint32_t kInt16 = 0xffffff05u;
    constexpr uint32_t kString = 0xffffff02u;
    auto serSize = [](uint32_t n) { return n << 16; };

    Bytes blob;
    blob.Tag("BETH");
    blob.U32(8);
    blob.U32(4);
    blob.U32(0);
    blob.Tag("STRT");
    blob.U32(uint32_t(strt.size()));
    blob.Str(reinterpret_cast<const char *>(strt.data()), strt.size());

    auto pushClass = [&](uint32_t nameOff, const std::vector<BethField> &fields) {
        blob.Tag("CLAS");
        blob.U32(uint32_t(12 + fields.size() * 12));
        blob.U32(nameOff);
        blob.U32(0);
        blob.U16(0);
        blob.U16(uint16_t(fields.size()));
        for (const BethField &f : fields) {
            blob.U32(f.name);
            blob.U32(f.type);
            blob.U32(f.flags);
        }
    };
    pushClass(sX4, {{sx, kFloat, serSize(4)}, {sy, kFloat, serSize(4)}, {sz, kFloat, serSize(4)}, {sw, kFloat, serSize(4)}});
    pushClass(sDusk,
              {{sDc, sX4, serSize(16)}, {sTs, kFloat, serSize(4)}, {sTe, kFloat, serSize(4)}});
    pushClass(sNight,
              {{sDc, sX4, serSize(16)}, {sDi, kFloat, serSize(4)}, {sGc, sX4, serSize(16)}});
    pushClass(sRoot, {
                           {sPP, kInt16, serSize(8)},
                           {sSC, sX4, serSize(16)},
                           {sSI, kFloat, serSize(4)},
                           {sSG, sX4, serSize(16)},
                           {sSdt, kString, serSize(8)},
                           {sMin, kFloat, serSize(4)},
                           {sMax, kFloat, serSize(4)},
                           {sDD, sDusk, serSize(24)},
                           {sNP, sNight, serSize(36)},
                       });

    if (!diff) {
        Bytes o;
        o.U32(sRoot);
        o.U16(uint16_t(int16_t(-243)));
        for (int i = 0; i < 6; ++i)
            o.U8(0xAA);
        for (float v : {1.0f, 0.5f, 0.25f, 1.0f})
            o.F32(v);
        o.F32(15000.0f);
        for (float v : {0.9f, 0.8f, 0.7f, 1.0f})
            o.F32(v);
        const std::string tex = "Data/Textures/Sky/TestSun.dds";
        o.U16(uint16_t(tex.size() + 1));
        o.Str(tex.data(), tex.size());
        o.U8(0);
        o.F32(0.03f);
        o.F32(0.15f);
        for (float v : {0.6f, 0.7f, 0.8f, 1.0f})
            o.F32(v);
        o.F32(40.0f);
        o.F32(70.0f);
        for (float v : {0.1f, 0.2f, 0.3f, 1.0f})
            o.F32(v);
        o.F32(80.0f);
        for (float v : {0.01f, 0.02f, 0.03f, 1.0f})
            o.F32(v);
        blob.Tag("OBJT");
        blob.U32(uint32_t(o.b.size()));
        blob.Append(o);
    } else {
        Bytes d;
        d.U32(sRoot);
        d.U16(0);
        d.U16(uint16_t(int16_t(-2)));
        for (int i = 0; i < 6; ++i)
            d.U8(0);
        d.U16(7);
        d.U16(0);
        const float dir[4] = {0.9f, 0.8f, 0.7f, 1.0f};
        for (int i = 0; i < 4; ++i) {
            d.U16(uint16_t(i));
            d.F32(dir[i]);
        }
        d.U16(0xFFFF);
        d.U16(0xFFFF);
        d.U16(8);
        d.U16(1);
        d.F32(55.0f);
        d.U16(0xFFFF);
        d.U16(0xFFFF);
        blob.Tag("DIFF");
        blob.U32(uint32_t(d.b.size()));
        blob.Append(d);
    }
    return blob;
}

Bytes MakePndtGnam(uint32_t systemId, uint32_t parentOrder, uint32_t orderIndex)
{
    Bytes body;
    body.U32(systemId);
    body.U32(parentOrder);
    body.U32(orderIndex);
    return MakeSub("GNAM", body);
}

Bytes MakePndtHnam(const std::string &planetType)
{
    Bytes body;
    body.U32(0); // 4 ignored header bytes
    for (int k = 0; k < 7; ++k) {
        const std::string s = (k == 5) ? planetType : ("s" + std::to_string(k));
        body.U32(uint32_t(s.size()));
        body.Str(s.data(), s.size());
    }
    return MakeSub("HNAM", body);
}

Bytes BuildSyntheticEsm()
{
    Bytes hedr;
    hedr.F32(0.96f);
    hedr.U32(0);
    hedr.U32(0x800);
    Bytes tes4 = MakeRecord("TES4", 0, MakeSub("HEDR", hedr));

    Bytes objects;

    // STDT 0x100.
    {
        Bytes p;
        p.Append(MakeSubStr("EDID", "TestStar"));
        Bytes orbited;
        for (int i = 0; i < 20; ++i)
            orbited.U8(0);
        {
            Bytes comp;
            comp.ZString("BGSOrbitedDataComponent_Component");
            p.Append(MakeSub("BFCB", comp));
            p.Append(MakeSub("DATA", orbited));
            p.Append(MakeSub("BFCE", Bytes{}));
        }
        {
            Bytes comp;
            comp.ZString("BGSStarDataComponent_Component");
            p.Append(MakeSub("BFCB", comp));
            Bytes data;
            const std::string cat = "TESTCAT";
            const std::string spec = "G5";
            data.U32(uint32_t(cat.size()));
            data.Str(cat.data(), cat.size());
            data.U32(uint32_t(spec.size()));
            data.Str(spec.data(), spec.size());
            data.F32(4.25f);
            data.F32(2.5e30f);
            data.F32(0.8f);
            data.F32(1.9f);
            data.U32(77);
            data.U32(888);
            data.U32(9999);
            p.Append(MakeSub("DATA", data));
            p.Append(MakeSub("BFCE", Bytes{}));
        }
        p.Append(MakeSubStr("FULL", "Localized Star Name"));
        p.Append(MakeSubStr("ANAM", "Test System"));
        Bytes bnam;
        bnam.F32(1.5f);
        bnam.F32(-2.5f);
        bnam.F32(3.25f);
        p.Append(MakeSub("BNAM", bnam));
        p.Append(MakeSubU32("DNAM", 0x1234));
        p.Append(MakeSubU32("ENAM", 0xAABBCCDDu));
        p.Append(MakeSubU32("PNAM", 0x103u)); // Diff SUNP 0x103 -> parent 0x102 resolves SunColor
        objects.Append(MakeRecord("STDT", 0x100, p));
    }

    // Second playable star STDT 0x105.
    {
        Bytes p;
        p.Append(MakeSubStr("EDID", "SecondStar"));
        p.Append(MakeSubStr("FULL", "Second Star System"));
        p.Append(MakeSubStr("ANAM", "Second System"));
        Bytes bnam;
        bnam.F32(-4.0f);
        bnam.F32(6.0f);
        bnam.F32(1.0f);
        p.Append(MakeSub("BNAM", bnam));
        p.Append(MakeSubU32("DNAM", 0x2000u));
        p.Append(MakeSubU32("ENAM", 0xFF336699u));
        p.Append(MakeSubU32("PNAM", 0x102u));
        objects.Append(MakeRecord("STDT", 0x105, p));
    }

    // Underscore test star (should be filtered from StarMap).
    {
        Bytes p;
        p.Append(MakeSubStr("EDID", "_TestStar"));
        p.Append(MakeSubStr("ANAM", "Hidden Test Star"));
        Bytes bnam;
        bnam.F32(99.0f);
        bnam.F32(99.0f);
        bnam.F32(0.0f);
        p.Append(MakeSub("BNAM", bnam));
        p.Append(MakeSubU32("DNAM", 0x3000u));
        objects.Append(MakeRecord("STDT", 0x106, p));
    }

    // Positionless placeholder star (should be filtered from StarMap).
    {
        Bytes p;
        p.Append(MakeSubStr("EDID", "NoPosStar"));
        p.Append(MakeSubStr("ANAM", "Positionless Star"));
        p.Append(MakeSubU32("DNAM", 0x4000u));
        objects.Append(MakeRecord("STDT", 0x107, p));
    }

    // PNDT 0x101 (primary planet in TestStar).
    {
        Bytes p;
        p.Append(MakeSubStr("EDID", "TestPlanet"));
        p.Append(MakeSubU32("FNAM", 0x1357u));
        p.Append(MakeSubStr("ANAM", "Test Planet"));
        p.Append(MakePndtGnam(0x1234u, 0u, 1u));
        p.Append(MakePndtHnam("Rock"));
        Bytes f1;
        for (int i = 0; i < 24; ++i)
            f1.U8(uint8_t(i + 1));
        p.Append(MakeSub("FNAM", f1));
        Bytes f2;
        for (int i = 0; i < 24; ++i)
            f2.U8(uint8_t(0x80 + i));
        p.Append(MakeSub("FNAM", f2));
        p.Append(MakeSubF32("TEMP", 12.5f));
        p.Append(MakeSubF32("DENS", 2.25f));
        p.Append(MakeSubF32("PHLA", 0.5f));
        p.Append(MakeSubU32("RSCS", 0xCAFEBABEu));
        objects.Append(MakeRecord("PNDT", 0x101, p));
    }

    // PNDT 0x108 (moon orbiting TestPlanet orderIndex 1).
    {
        Bytes p;
        p.Append(MakeSubStr("EDID", "TestMoon"));
        p.Append(MakeSubStr("ANAM", "Test Moon"));
        p.Append(MakePndtGnam(0x1234u, 1u, 2u));
        p.Append(MakePndtHnam("Barren"));
        p.Append(MakeSubF32("TEMP", -40.0f));
        objects.Append(MakeRecord("PNDT", 0x108, p));
    }

    // PNDT 0x109 (underscore helper record -> excluded from StarMap planets).
    {
        Bytes p;
        p.Append(MakeSubStr("EDID", "_HelperOrbitalMarker"));
        p.Append(MakeSubStr("ANAM", "Helper Marker"));
        p.Append(MakePndtGnam(0x1234u, 0u, 3u));
        p.Append(MakePndtHnam("Gas G."));
        objects.Append(MakeRecord("PNDT", 0x109, p));
    }

    // PNDT 0x10A (planet in SecondStar).
    {
        Bytes p;
        p.Append(MakeSubStr("EDID", "SecondPlanet"));
        p.Append(MakeSubStr("FULL", "Second Planet"));
        p.Append(MakeSubU32("FNAM", 0u));
        p.Append(MakePndtGnam(0x2000u, 0u, 1u));
        p.Append(MakePndtHnam("Ice G."));
        p.Append(MakeSubF32("TEMP", -120.0f));
        objects.Append(MakeRecord("PNDT", 0x10A, p));
    }

    // SUNP 0x102 full REFL.
    {
        Bytes p;
        p.Append(MakeSubStr("EDID", "TestSunFull"));
        p.Append(MakeSub("REFL", BuildSunBlob(false)));
        objects.Append(MakeRecord("SUNP", 0x102, p));
    }
    // SUNP 0x103 RDIF override of 0x102.
    {
        Bytes p;
        p.Append(MakeSubStr("EDID", "TestSunDiff"));
        p.Append(MakeSubU32("RFDP", 0x102));
        p.Append(MakeSub("RDIF", BuildSunBlob(true)));
        objects.Append(MakeRecord("SUNP", 0x103, p));
    }

    // GBFM 0x104 with SAIA.
    {
        Bytes p;
        p.Append(MakeSubStr("EDID", "TestShip"));
        Bytes comp;
        comp.ZString("BGSSpaceshipAIActor_Component");
        p.Append(MakeSub("BFCB", comp));
        p.Append(MakeSubU32("SAIA", 0xA1B2C3D4u));
        p.Append(MakeSub("BFCE", Bytes{}));
        objects.Append(MakeRecord("GBFM", 0x104, p));
    }

    Bytes group;
    group.Tag("GRUP");
    group.U32(uint32_t(24 + objects.b.size()));
    group.Tag("GBFM");
    group.U32(0);
    group.U32(0);
    group.U32(0);
    group.Append(objects);

    Bytes cellPayload;
    cellPayload.Append(MakeSubStr("EDID", "TestCell"));
    Bytes cellData;
    cellData.U8(0);
    cellPayload.Append(MakeSub("DATA", cellData));
    Bytes cellRec = MakeRecord("CELL", 0x900, cellPayload);
    Bytes cellGroup;
    cellGroup.Tag("GRUP");
    cellGroup.U32(uint32_t(24 + cellRec.b.size()));
    cellGroup.Tag("CELL");
    cellGroup.U32(0);
    cellGroup.U32(0);
    cellGroup.U32(0);
    cellGroup.Append(cellRec);

    Bytes out;
    out.Append(tes4);
    out.Append(group);
    out.Append(cellGroup);
    return out;
}

bool Near(float a, float b, float eps = 1e-4f)
{
    return std::fabs(a - b) <= eps;
}

void TestSynthetic()
{
    const Bytes esm = BuildSyntheticEsm();
    EsmPlugin plugin;
    std::string err;
    const bool parsed = EsmReader::Parse(esm.b.data(), esm.b.size(), plugin, err);
    CHECK(parsed);
    if (!parsed) {
        std::fprintf(stderr, "synthetic ESM parse error: %s\n", err.c_str());
        return;
    }

    const EsmObject *starObj = plugin.FindObject(0x100);
    CHECK(starObj != nullptr);
    if (starObj != nullptr) {
        const EsmStarData &s = starObj->star;
        CHECK(s.present);
        CHECK(s.displayName == "Test System");
        CHECK(starObj->fullName == "Localized Star Name");
        CHECK(s.hasParsecLocation && Near(s.parsecPosition[0], 1.5f) && Near(s.parsecPosition[1], -2.5f) &&
              Near(s.parsecPosition[2], 3.25f));
        CHECK(s.systemId == 0x1234u);
        CHECK(s.color == 0xAABBCCDDu);
        CHECK(s.binaryStar == 0u);
        CHECK(s.sunPreset == 0x103u);
        CHECK(s.catalogueId == "TESTCAT");
        CHECK(s.spectralClass == "G5");
        CHECK(Near(s.magnitude, 4.25f));
        CHECK(Near(s.massSolarMasses, 2.5e30f, 1e25f));
        CHECK(Near(s.innerHabitableZone, 0.8f));
        CHECK(Near(s.outerHabitableZone, 1.9f));
        CHECK(s.hip == 77u);
        CHECK(s.radius == 888u);
        CHECK(s.temperatureK == 9999u);
        CHECK(s.starDataValid);
    }

    const EsmObject *planetObj = plugin.FindObject(0x101);
    CHECK(planetObj != nullptr);
    if (planetObj != nullptr) {
        const EsmPlanetData &p = planetObj->planet;
        CHECK(p.present);
        CHECK(p.flags == 0x1357u);
        CHECK(p.starSystem == "Test Planet");
        CHECK(p.hasSystemLink);
        CHECK(p.systemId == 0x1234u);
        CHECK(p.parentOrder == 0u);
        CHECK(p.orderIndex == 1u);
        CHECK(p.planetType == "Rock");
        CHECK(Near(p.temperature, 12.5f));
        CHECK(Near(p.density, 2.25f));
        CHECK(Near(p.phase, 0.5f));
        CHECK(p.resources == 0xCAFEBABEu);
        CHECK(p.repeatedFlagPayloads.size() == 2u);
        if (p.repeatedFlagPayloads.size() == 2u) {
            CHECK(p.repeatedFlagPayloads[0].size() == 24u && p.repeatedFlagPayloads[0][0] == 1u &&
                  p.repeatedFlagPayloads[0][23] == 24u);
            CHECK(p.repeatedFlagPayloads[1].size() == 24u && p.repeatedFlagPayloads[1][0] == 0x80u);
        }
    }

    const EsmObject *sunObj = plugin.FindObject(0x102);
    CHECK(sunObj != nullptr);
    if (sunObj != nullptr) {
        const EsmSunPresetData &s = sunObj->sunPreset;
        CHECK(s.present && !s.isDiff && s.parentFormId == 0u);
        CHECK(Near(s.sunColor[0], 1.0f) && Near(s.sunColor[1], 0.5f) && Near(s.sunColor[2], 0.25f) &&
              Near(s.sunColor[3], 1.0f));
        CHECK(Near(s.sunIlluminance, 15000.0f));
        CHECK(Near(s.sunGlareColor[0], 0.9f) && Near(s.sunGlareColor[1], 0.8f) &&
              Near(s.sunGlareColor[2], 0.7f) && Near(s.sunGlareColor[3], 1.0f));
        CHECK(s.sunDiskTexture == "Data/Textures/Sky/TestSun.dds");
        CHECK(Near(s.sunDiskScreenSizeMin, 0.03f) && Near(s.sunDiskScreenSizeMax, 0.15f));
        CHECK(Near(s.duskDawnColor[0], 0.6f) && Near(s.duskDawnColor[1], 0.7f) &&
              Near(s.duskDawnColor[2], 0.8f) && Near(s.duskDawnColor[3], 1.0f));
        CHECK(Near(s.transitionStartAngle, 40.0f) && Near(s.transitionEndAngle, 70.0f));
        CHECK(Near(s.nightColor[0], 0.1f) && Near(s.nightColor[1], 0.2f) &&
              Near(s.nightColor[2], 0.3f) && Near(s.nightColor[3], 1.0f));
        CHECK(Near(s.nightIlluminance, 80.0f));
        CHECK(Near(s.nightGlareColor[0], 0.01f) && Near(s.nightGlareColor[1], 0.02f) &&
              Near(s.nightGlareColor[2], 0.03f) && Near(s.nightGlareColor[3], 1.0f));
    }

    const EsmObject *sunDiffObj = plugin.FindObject(0x103);
    CHECK(sunDiffObj != nullptr);
    if (sunDiffObj != nullptr) {
        const EsmSunPresetData &s = sunDiffObj->sunPreset;
        CHECK(s.present && s.isDiff && s.parentFormId == 0x102u);
        CHECK(Near(s.duskDawnColor[0], 0.9f) && Near(s.duskDawnColor[1], 0.8f) &&
              Near(s.duskDawnColor[2], 0.7f) && Near(s.duskDawnColor[3], 1.0f));
        CHECK(Near(s.nightIlluminance, 55.0f));
        CHECK(Near(s.sunIlluminance, 1.0f));
        CHECK(s.sunDiskTexture.empty());
    }

    const EsmObject *shipObj = plugin.FindObject(0x104);
    CHECK(shipObj != nullptr);
    if (shipObj != nullptr) {
        CHECK(shipObj->spaceship.present);
        CHECK(shipObj->spaceship.hasAiActor);
        CHECK(shipObj->spaceship.aiActor == 0xA1B2C3D4u);
    }

    // StarMap build, SUNP parent-chain resolution, filtering, moon parentage, projection and picking.
    StarMap map = StarMap::Build(plugin);
    CHECK(map.systems.size() == 2u);
    CHECK(map.FindSystem("_TestStar") == -1);
    CHECK(map.FindSystem("NoPosStar") == -1);
    const int idx0 = map.FindSystem("TestStar");
    const int idx1 = map.FindSystem("SecondStar");
    CHECK(idx0 >= 0 && idx1 >= 0 && idx0 != idx1);
    if (idx0 >= 0) {
        const StarMapSystem &sys = map.systems[size_t(idx0)];
        CHECK(sys.systemId == 0x1234u);
        CHECK(sys.hasSunColor);
        CHECK(Near(sys.sunColor[0], 1.0f) && Near(sys.sunColor[1], 0.5f) && Near(sys.sunColor[2], 0.25f));
        CHECK(sys.planets.size() == 2u);
        if (sys.planets.size() == 2u) {
            CHECK(sys.planets[0].editorId == "TestPlanet" && sys.planets[0].parentOrder == 0u &&
                  sys.planets[0].orderIndex == 1u && sys.planets[0].type == "Rock");
            CHECK(sys.planets[1].editorId == "TestMoon" && sys.planets[1].parentOrder == 1u &&
                  sys.planets[1].orderIndex == 2u && sys.planets[1].type == "Barren");
        }
    }
    if (idx1 >= 0) {
        const StarMapSystem &sys = map.systems[size_t(idx1)];
        CHECK(sys.planets.size() == 1u);
        if (sys.planets.size() == 1u)
            CHECK(sys.planets[0].name == "Second Planet" && sys.planets[0].type == "Ice G.");
    }

    CHECK(!map.HasView());
    CHECK(map.SetViewport(10.0f, 20.0f, 800.0f, 600.0f));
    CHECK(!map.SetViewport(10.0f, 20.0f, 800.0f, 600.0f));
    map.Frame(24.0f);
    CHECK(map.HasView());
    if (idx0 >= 0 && idx1 >= 0) {
        float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
        CHECK(map.Project(size_t(idx0), x0, y0));
        CHECK(map.Project(size_t(idx1), x1, y1));
        CHECK(x0 > x1 && y0 > y1); // TestStar (1.5,-2.5) is bottom-right of SecondStar (-4,6) in screen space
        CHECK(map.Pick(x0 + 3.0f, y0 - 2.0f, 12.0f) == idx0);
        CHECK(map.Pick(x1, y1, 12.0f) == idx1);
        CHECK(map.Pick(-5000.0f, -5000.0f, 12.0f) == -1);

        const float prePanX = x0;
        map.Pan(50.0f, 0.0f);
        float postPanX = 0.0f, postPanY = 0.0f;
        CHECK(map.Project(size_t(idx0), postPanX, postPanY));
        CHECK(Near(postPanX, prePanX + 50.0f, 1e-2f));

        // Zooming centered on (postPanX, postPanY) keeps that screen point anchored.
        map.ZoomAt(postPanX, postPanY, 2.0f);
        float postZoomX = 0.0f, postZoomY = 0.0f;
        CHECK(map.Project(size_t(idx0), postZoomX, postZoomY));
        CHECK(Near(postZoomX, postPanX, 1e-2f) && Near(postZoomY, postPanY, 1e-2f));
    }
}

std::string RetailEsmPath()
{
#ifdef _WIN32
    char *value = nullptr;
    size_t valueLen = 0;
    if (_dupenv_s(&value, &valueLen, "OPENCK_TEST_STARFIELD_ESM") != 0 || value == nullptr)
        return {};
    std::string out(value);
    std::free(value);
    return out;
#else
    return {};
#endif
}

void TestRetail()
{
    const std::string envPath = RetailEsmPath();
    if (envPath.empty())
        return;
    if (!std::filesystem::exists(envPath)) {
        std::fprintf(stderr, "OPENCK_TEST_STARFIELD_ESM path does not exist: %s\n", envPath.c_str());
        ++gFailures;
        return;
    }
    EsmPlugin plugin;
    std::string err;
    const bool loaded = EsmReader::LoadFile(envPath, plugin, err);
    CHECK(loaded);
    if (!loaded) {
        std::fprintf(stderr, "retail Starfield.esm load error: %s\n", err.c_str());
        return;
    }

    size_t stdtCount = 0, pndtCount = 0, sunpCount = 0, saiaCount = 0;
    const EsmObject *sol = nullptr;
    const EsmObject *alpha = nullptr;
    const EsmObject *volii = nullptr;
    const EsmObject *jemison = nullptr;
    const EsmObject *akila = nullptr;
    const EsmObject *voliiAlpha = nullptr;
    const EsmObject *earth = nullptr;
    const EsmObject *sunTemplate = nullptr;
    const EsmObject *sunVectera = nullptr;
    const EsmObject *naginata = nullptr;
    for (const EsmObject &o : plugin.objects) {
        if (o.type == "STDT") {
            ++stdtCount;
            if (o.editorId == "SolStar") sol = &o;
            else if (o.editorId == "AlphaCentauriStar") alpha = &o;
            else if (o.editorId == "VoliiStar") volii = &o;
        } else if (o.type == "PNDT") {
            ++pndtCount;
            if (o.editorId == "JemisonPlanetData") jemison = &o;
            else if (o.editorId == "AkilaPlanetData") akila = &o;
            else if (o.editorId == "VoliiAlphaPlanetData") voliiAlpha = &o;
            else if (o.editorId == "EarthPlanetData") earth = &o;
        } else if (o.type == "SUNP") {
            ++sunpCount;
            if (o.editorId == "SunPresetTypeMTemplate") sunTemplate = &o;
            else if (o.editorId == "SunPresetVectera") sunVectera = &o;
        } else if (o.type == "GBFM" && o.spaceship.hasAiActor) {
            ++saiaCount;
            if (o.editorId == "Combat_B_Generic_Naginata02_Template")
                naginata = &o;
        }
    }
    CHECK(stdtCount == 123u);
    CHECK(pndtCount == 1765u);
    CHECK(sunpCount == 52u);
    CHECK(saiaCount == 1522u);
    CHECK(naginata != nullptr);
    if (naginata != nullptr) {
        CHECK(naginata->formId == 0x2548u);
        CHECK(naginata->spaceship.aiActor == 0x2549u);
    }

    CHECK(sol != nullptr);
    if (sol != nullptr) {
        const EsmStarData &s = sol->star;
        CHECK(s.present && s.displayName == "SOL");
        CHECK(s.catalogueId == "SOL" && s.spectralClass == "G2");
        CHECK(Near(s.magnitude, 4.85f) && Near(s.massSolarMasses, 1.99e30f, 1e25f));
        CHECK(Near(s.innerHabitableZone, 0.75f) && Near(s.outerHabitableZone, 1.76f));
        CHECK(s.hip == 0u && s.radius == 696300u && s.temperatureK == 5830u);
        CHECK(s.sunPreset == 0x134249u);
        CHECK(s.starDataValid && s.hasParsecLocation);
    }
    CHECK(alpha != nullptr);
    if (alpha != nullptr) {
        const EsmStarData &s = alpha->star;
        CHECK(s.displayName == "Alpha Centauri");
        CHECK(s.catalogueId == "Gl 559A" && s.spectralClass == "G2");
        CHECK(s.hip == 71683u && s.radius == 862420u && s.temperatureK == 5790u);
    }
    CHECK(volii != nullptr);
    if (volii != nullptr) {
        const EsmStarData &s = volii->star;
        CHECK(s.displayName == "Volii");
        CHECK(s.catalogueId == "Gl 506" && s.spectralClass == "G5");
        CHECK(s.hip == 64924u && s.radius == 647559u && s.temperatureK == 5575u);
    }

    CHECK(jemison != nullptr);
    if (jemison != nullptr) {
        const EsmPlanetData &p = jemison->planet;
        CHECK(p.present && p.starSystem == "Jemison");
        CHECK(Near(p.temperature, 21.0f) && Near(p.density, 4.29f) && Near(p.phase, 189.0f));
        CHECK(p.repeatedFlagPayloads.size() == 1u);
    }
    CHECK(akila != nullptr);
    if (akila != nullptr) {
        const EsmPlanetData &p = akila->planet;
        CHECK(p.present && p.starSystem == "Akila");
        CHECK(Near(p.temperature, 11.0f) && Near(p.density, 5.7f) && Near(p.phase, 279.0f));
    }
    CHECK(voliiAlpha != nullptr);
    if (voliiAlpha != nullptr) {
        const EsmPlanetData &p = voliiAlpha->planet;
        CHECK(p.present && p.starSystem == "Volii Alpha");
        CHECK(Near(p.temperature, 27.0f) && Near(p.density, 6.25f) && Near(p.phase, 76.0f));
    }
    CHECK(earth != nullptr);
    if (earth != nullptr) {
        const EsmPlanetData &p = earth->planet;
        CHECK(p.starSystem == "Earth");
        CHECK(Near(p.temperature, -1.0f) && Near(p.density, 5.51f) && Near(p.phase, 335.0f));
        CHECK(p.hasSurfaceGravity && Near(p.surfaceGravityG, 1.0f));
    }

    CHECK(sunTemplate != nullptr);
    if (sunTemplate != nullptr) {
        const EsmSunPresetData &s = sunTemplate->sunPreset;
        CHECK(s.present && !s.isDiff);
        CHECK(Near(s.sunColor[0], 1.0f) && Near(s.sunColor[1], 0.882353f) &&
              Near(s.sunColor[2], 0.788235f) && Near(s.sunColor[3], 1.0f));
        CHECK(Near(s.sunIlluminance, 20000.0f));
        CHECK(s.sunDiskTexture == "Data/Textures/Sky/SunDisk_color.dds");
        CHECK(Near(s.sunDiskScreenSizeMin, 0.02f) && Near(s.sunDiskScreenSizeMax, 0.138f));
        CHECK(Near(s.transitionStartAngle, 50.0f) && Near(s.transitionEndAngle, 80.0f));
        CHECK(Near(s.nightIlluminance, 100.0f));
        CHECK(Near(s.nightColor[0], 0.247059f) && Near(s.nightColor[1], 0.498039f) &&
              Near(s.nightColor[2], 0.611765f));
        CHECK(Near(s.nightGlareColor[0], 0.0f) && Near(s.nightGlareColor[1], 0.0f) &&
              Near(s.nightGlareColor[2], 0.0f) && Near(s.nightGlareColor[3], 1.0f));
    }
    CHECK(sunVectera != nullptr);
    if (sunVectera != nullptr) {
        const EsmSunPresetData &s = sunVectera->sunPreset;
        CHECK(s.present && s.isDiff && s.parentFormId == 943798u);
        CHECK(Near(s.duskDawnColor[0], 0.928573f) && Near(s.duskDawnColor[1], 0.778744f) &&
              Near(s.duskDawnColor[2], 0.658854f) && Near(s.duskDawnColor[3], 1.0f));
    }

    // Retail StarMap verification: playable count, Sol 39 bodies, moons, SUNP resolution, projection/picking.
    StarMap map = StarMap::Build(plugin);
    CHECK(map.systems.size() == 120u);
    const int solIdx = map.FindSystem("SolStar");
    const int alphaIdx = map.FindSystem("AlphaCentauriStar");
    const int voliiIdx = map.FindSystem("VoliiStar");
    const int cheyenneIdx = map.FindSystem("CheyenneStar");
    CHECK(solIdx >= 0 && alphaIdx >= 0 && voliiIdx >= 0 && cheyenneIdx >= 0);
    if (solIdx >= 0) {
        const StarMapSystem &solMap = map.systems[size_t(solIdx)];
        CHECK(solMap.hasSunColor);
        CHECK(solMap.planets.size() == 30u);
        bool foundEarth = false, foundLunaMoon = false;
        for (const StarMapPlanet &bp : solMap.planets) {
            if (bp.editorId == "EarthPlanetData")
                foundEarth = (bp.parentOrder == 0u && !bp.type.empty());
            else if (bp.editorId == "LunaPlanetData")
                foundLunaMoon = (bp.parentOrder != 0u);
        }
        CHECK(foundEarth);
        CHECK(foundLunaMoon);
    }
    if (alphaIdx >= 0) {
        const StarMapSystem &a = map.systems[size_t(alphaIdx)];
        bool hasJemison = false;
        for (const StarMapPlanet &bp : a.planets)
            if (bp.editorId == "JemisonPlanetData") hasJemison = true;
        CHECK(hasJemison);
    }
    map.SetViewport(0.0f, 0.0f, 1000.0f, 700.0f);
    map.Frame(24.0f);
    CHECK(map.HasView());
    if (solIdx >= 0) {
        float sx = 0.0f, sy = 0.0f;
        CHECK(map.Project(size_t(solIdx), sx, sy));
        CHECK(map.Pick(sx, sy, 12.0f) == solIdx);
    }
}

} // namespace

int main()
{
    TestSynthetic();
    TestRetail();
    if (gFailures != 0) {
        std::fprintf(stderr, "Phase5 Starfield ESM & StarMap: %d/%d checks failed\n", gFailures, gChecks);
        return 1;
    }
    std::fprintf(stderr, "Phase5 Starfield ESM & StarMap: %d checks passed\n", gChecks);
    return 0;
}
