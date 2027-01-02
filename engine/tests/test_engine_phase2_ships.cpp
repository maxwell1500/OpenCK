// Phase 2 tests: GBFM/PKIN parsing, BUO4 blueprint, PRPS stats aggregation, SHWB weapon groups,
// and optional retail Starfield.esm Frontier assertion.
#include "game/SpaceshipSystem.hpp"
#include "io/EsmReader.hpp"
#include "physics/Ragdoll.hpp"
#include "render/GameWorld.hpp"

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
    PhysicsWorld::InitializeJolt();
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

    // FLKW/FLFM sequence pairing (omitted tags must not shift keywords) and case-insensitive
    // AVIF editorId PRPS aggregation.
    {
        EsmPlugin p;
        auto addObj = [&](EsmObject o) {
            p.objectIndex[o.formId] = p.objects.size();
            p.objects.push_back(std::move(o));
        };
        EsmObject healthStat;
        healthStat.formId = 0xA1;
        healthStat.type = "AVIF";
        healthStat.editorId = "HEALTH";
        addObj(healthStat);
        EsmObject massStat;
        massStat.formId = 0xA2;
        massStat.type = "AVIF";
        massStat.editorId = "spaceshipPartMass";
        addObj(massStat);
        EsmObject pkin;
        pkin.formId = 0xB1;
        pkin.type = "PKIN";
        pkin.packIn.present = true;
        pkin.packIn.cellFormId = 0xC1;
        addObj(pkin);
        EsmObject module;
        module.formId = 0xB0;
        module.type = "GBFM";
        module.editorId = "SMS_LinkTest";
        module.spaceship.present = true;
        module.spaceship.flkw = {0x662fu, 0x55e9u};
        module.spaceship.flfm = {0xB1u};
        // Sequence: exterior keyword omitted its FLFM; interior keyword pairs with the PKIN.
        module.spaceship.flSequence = {{0u, 0x662fu}, {0u, 0x55e9u}, {1u, 0xB1u}};
        EsmShipPrps hp;
        hp.avif = 0xA1u;
        hp.value = 7.0f;
        EsmShipPrps mp;
        mp.avif = 0xA2u;
        mp.value = 9.5f;
        module.spaceship.prps = {hp, mp};
        addObj(module);
        EsmObject tpl;
        tpl.formId = 0xB2;
        tpl.type = "GBFM";
        tpl.editorId = "LinkTest_Template";
        tpl.spaceship.present = true;
        Bytes b;
        b.U32(0xB0u); b.U32(0);
        b.F32(0.0f); b.F32(0.0f); b.F32(0.0f);
        b.F32(0.0f); b.F32(0.0f); b.F32(0.0f);
        b.U32(0);
        tpl.spaceship.buo4 = b.b;
        addObj(tpl);
        AssembledSpaceship linked;
        std::string lerr;
        CHECK(AssembleSpaceship(p, 0xB2, linked, lerr));
        CHECK(linked.modules.size() == 1u);
        if (!linked.modules.empty()) {
            CHECK(linked.modules[0].exteriorCell == 0u);
            CHECK(linked.modules[0].interiorCell == 0xC1u);
        }
        CHECK(std::fabs(linked.stats.hullHealth - 7.0f) < 0.01f);
        CHECK(std::fabs(linked.stats.mass - 9.5f) < 0.01f);
    }

    // Helper-REFR filtering: marker gizmos and initially-disabled FX must be skipped.
    {
        EsmPlugin filterPlugin;
        auto addFilterObj = [&](EsmObject o) {
            filterPlugin.objectIndex[o.formId] = filterPlugin.objects.size();
            filterPlugin.objects.push_back(std::move(o));
        };
        EsmObject marker;
        marker.formId = 1;
        marker.type = "STAT";
        marker.editorId = "XMarker";
        marker.modelPath = "markers\\markerx.nif";
        addFilterObj(marker);
        EsmObject normal;
        normal.formId = 2;
        normal.type = "STAT";
        normal.editorId = "ShipHull";
        normal.modelPath = "ships/hull.nif";
        addFilterObj(normal);
        EsmRef markerRef;
        markerRef.baseFormId = 1;
        CHECK(IsSpaceshipHelperRef(filterPlugin, markerRef));
        EsmRef normalRef;
        normalRef.baseFormId = 2;
        CHECK(!IsSpaceshipHelperRef(filterPlugin, normalRef));
        EsmRef disabledRef;
        disabledRef.baseFormId = 2;
        disabledRef.initiallyDisabled = true;
        CHECK(IsSpaceshipHelperRef(filterPlugin, disabledRef));
        // Frontier exterior PKIN helpers verified against retail Starfield.esm.
        struct HelperModel {
            uint32_t formId;
            const char *type;
            const char *editorId;
            const char *modelPath;
        };
        const HelperModel helpers[] = {
            {3, "STAT", "ShipExt_PushOutCollider", "Ships\\Modules\\ShipExt_PushOutCollider.nif"},
            {4, "MSTT", "CameraLeveler", "Ships\\Discovery\\CameraLeveler.nif"},
            {5, "MSTT", "SMOD_FX_EngineMainLG", "Ships\\Modules\\ModuleEffects\\SMOD_FX_EngineMainLG.nif"},
            {6, "MSTT", "SMOD_LandEng_Nova_RE-J01_PORT_FORE",
             "Ships\\rigged\\landengnova\\PortFore\\CharacterAssets\\smod_landeng_nova_re-j01_port_fore.nif"},
        };
        for (const HelperModel &h : helpers) {
            EsmObject obj;
            obj.formId = h.formId;
            obj.type = h.type;
            obj.editorId = h.editorId;
            obj.modelPath = h.modelPath;
            addFilterObj(obj);
            EsmRef ref;
            ref.baseFormId = h.formId;
            CHECK(IsSpaceshipHelperRef(filterPlugin, ref));
        }
        // Real landing engines/gears and plain "snap" names must NOT be filtered just for
        // containing landeng/snap; landeng only counts with FX/plume hints.
        EsmObject realGear;
        realGear.formId = 7;
        realGear.type = "MSTT";
        realGear.editorId = "SMOD_Lander_Nova_RE_J01_STBD";
        realGear.modelPath = "Ships\\Modules\\Lander\\SMOD_Lander_Nova_RE_J01_STBD.nif";
        addFilterObj(realGear);
        EsmRef gearRef;
        gearRef.baseFormId = 7;
        CHECK(!IsSpaceshipHelperRef(filterPlugin, gearRef));
        EsmObject realLandEngine;
        realLandEngine.formId = 8;
        realLandEngine.type = "MSTT";
        realLandEngine.editorId = "SMOD_LandEngine_Main";
        realLandEngine.modelPath = "Ships\\Modules\\ENG\\SMOD_LandEngine_Main.nif";
        addFilterObj(realLandEngine);
        EsmRef landEngineRef;
        landEngineRef.baseFormId = 8;
        CHECK(!IsSpaceshipHelperRef(filterPlugin, landEngineRef));
        EsmObject snapPart;
        snapPart.formId = 9;
        snapPart.type = "STAT";
        snapPart.editorId = "SnapDragonHullPanel";
        snapPart.modelPath = "Ships\\Modules\\SnapDragonHullPanel.nif";
        addFilterObj(snapPart);
        EsmRef snapRef;
        snapRef.baseFormId = 9;
        CHECK(!IsSpaceshipHelperRef(filterPlugin, snapRef));
        EsmObject snapHelper;
        snapHelper.formId = 10;
        snapHelper.type = "STAT";
        snapHelper.editorId = "ShipSnapBehaviorHelper04";
        snapHelper.modelPath = "Markers\\ShipMarkers\\ShipSnapBehaviorHelper04.nif";
        addFilterObj(snapHelper);
        EsmRef snapHelperRef;
        snapHelperRef.baseFormId = 10;
        CHECK(IsSpaceshipHelperRef(filterPlugin, snapHelperRef));
    }

    // 6-DOF flight model: acceleration from mass/thrust, speed clamp, dampeners, boost.
    {
        ship.stats.maxForwardSpeed = 150.0f;
        ship.stats.boostSpeed = 2.0f;
        const SpaceshipStats fs = ship.stats; // mass=16, thrust=7000
        ShipFlightState st;
        ShipFlightInput in;
        in.forward = 1.0f;
        in.dampeners = false;
        const float dt = 1.0f / 60.0f;
        for (int i = 0; i < 60; ++i) StepShipFlight(st, in, fs, dt);
        const float accelExpected = fs.engineThrust / fs.mass;
        const float expectedAfter1s = std::min(accelExpected, fs.maxForwardSpeed);
        CHECK(st.velocity.z < -expectedAfter1s * 0.9f); // forward is -Z, clamped by maxSpeed
        // Long boost run must clamp to maxSpeed * boost multiplier.
        in.boost = true;
        st.boostFuel = 1.0f;
        for (int i = 0; i < 600; ++i) StepShipFlight(st, in, fs, dt);
        const float speed = std::sqrt(st.velocity.x * st.velocity.x + st.velocity.y * st.velocity.y +
                                      st.velocity.z * st.velocity.z);
        CHECK(speed <= fs.maxForwardSpeed * (1.0f + 0.5f * fs.boostSpeed) * 1.01f + 0.01f);
        // Dampeners bleed velocity toward zero.
        ShipFlightInput stop;
        stop.dampeners = true;
        const float before = speed;
        for (int i = 0; i < 120; ++i) StepShipFlight(st, stop, fs, dt);
        const float after = std::sqrt(st.velocity.x * st.velocity.x + st.velocity.y * st.velocity.y +
                                      st.velocity.z * st.velocity.z);
        CHECK(after < before * 0.5f);
        // Angular input changes orientation; StepShipFlight is velocity-level only and
        // IntegrateShipKinematics applies pose (normalizing the quaternion).
        ShipFlightInput turn;
        turn.yaw = 1.0f;
        const Quat q0 = st.rotation;
        const Vec3 pos0 = st.position;
        for (int i = 0; i < 60; ++i) {
            StepShipFlight(st, turn, fs, dt);
            IntegrateShipKinematics(st, dt);
        }
        CHECK(std::fabs(st.rotation.y - q0.y) > 0.01f || std::fabs(st.rotation.w - q0.w) > 0.01f);
        const float qLen = std::sqrt(st.rotation.x * st.rotation.x + st.rotation.y * st.rotation.y +
                                     st.rotation.z * st.rotation.z + st.rotation.w * st.rotation.w);
        CHECK(std::fabs(qLen - 1.0f) < 1e-4f);
        // No double integration: velocity-level StepShipFlight must not move pose by itself.
        ShipFlightState poseState;
        poseState.velocity = {1.0f, 0.0f, 0.0f};
        poseState.angularVelocity = {0.0f, 1.0f, 0.0f};
        ShipFlightInput noInput;
        noInput.dampeners = false;
        StepShipFlight(poseState, noInput, fs, dt);
        CHECK(poseState.position.x == 0.0f && poseState.position.z == 0.0f);
        CHECK(poseState.rotation.y == 0.0f && poseState.rotation.w == 1.0f);
        (void)pos0;

        // Angular damping with dampeners on: no input bleeds angular velocity toward zero.
        ShipFlightState spinState;
        spinState.angularVelocity = {0.0f, 1.2f, 0.0f};
        ShipFlightInput damp;
        damp.dampeners = true;
        for (int i = 0; i < 60; ++i) StepShipFlight(spinState, damp, fs, dt);
        CHECK(std::fabs(spinState.angularVelocity.y) < 0.15f);
        ShipFlightState driftState;
        driftState.angularVelocity = {0.0f, 1.2f, 0.0f};
        ShipFlightInput newtonian;
        newtonian.dampeners = false;
        for (int i = 0; i < 60; ++i) StepShipFlight(driftState, newtonian, fs, dt);
        CHECK(std::fabs(driftState.angularVelocity.y) > 1.0f);
    }

    // SHWB weapon cooldown/ammo/mount and target hit detection.
    {
        ShipWeaponState ws;
        Vec3 muzzle{}, dir{};
        CHECK(FireShipWeapon(ws, 0, ship, muzzle, dir)); // laser
        CHECK(std::fabs(muzzle.x) + std::fabs(muzzle.y) + std::fabs(muzzle.z) > 0.01f);
        CHECK(!FireShipWeapon(ws, 0, ship, muzzle, dir)); // cooldown blocks immediate refire
        TickShipWeapons(ws, 0.2f);
        CHECK(FireShipWeapon(ws, 0, ship, muzzle, dir));
        ws.ammo[2] = 1;
        CHECK(FireShipWeapon(ws, 2, ship, muzzle, dir));
        CHECK(ws.ammo[2] == 0);
        CHECK(!FireShipWeapon(ws, 2, ship, muzzle, dir));
        const std::vector<Vec3> targets = {{0.0f, 0.0f, -20.0f}, {10.0f, 0.0f, -5.0f}};
        const std::vector<float> radii = {1.5f, 1.5f};
        float tHit = 0.0f;
        const int hit = TestShipProjectileHit({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, 200.0f, targets, radii, tHit);
        CHECK(hit == 0);
        CHECK(tHit > 18.0f && tHit < 22.0f);
        CHECK(TestShipProjectileHit({0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, 200.0f, targets, radii, tHit) == -1);

        // Rotated ship pose transforms the mount/direction into world space.
        Vec3 mw{}, dw{};
        const Quat yaw90 = Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, 1.5707963f);
        TransformShipMount({0.0f, 0.0f, -10.0f}, {0.0f, 0.0f, -1.0f}, {100.0f, 0.0f, 0.0f}, yaw90, mw, dw);
        CHECK(std::fabs(mw.x - 90.0f) < 0.05f && std::fabs(mw.z) < 0.05f);
        CHECK(dw.x < -0.99f);

        // Target damage + death handling.
        std::vector<ShipTarget> tg(2);
        tg[0].position = {0.0f, 0.0f, -20.0f};
        tg[0].radius = 2.0f;
        tg[0].health = tg[0].maxHealth = 50.0f;
        tg[1].position = {10.0f, 0.0f, -20.0f};
        tg[1].radius = 2.0f;
        tg[1].health = tg[1].maxHealth = 30.0f;
        float dealt = 0.0f;
        CHECK(!ApplyShipTargetDamage(tg, 0, 20.0f, dealt));
        CHECK(std::fabs(tg[0].health - 30.0f) < 0.01f && std::fabs(dealt - 20.0f) < 0.01f);
        CHECK(ApplyShipTargetDamage(tg, 0, 40.0f, dealt));
        CHECK(!tg[0].alive && tg[0].health == 0.0f && std::fabs(dealt - 50.0f) < 0.01f);
        CHECK(!ApplyShipTargetDamage(tg, 0, 10.0f, dealt)); // dead targets ignore further hits

        // Hitscan groups apply damage with the beam; missiles travel and damage on arrival.
        CHECK(ShipWeaponIsHitscan(0) && ShipWeaponIsHitscan(1) && !ShipWeaponIsHitscan(2));

        // Full shot pipeline: mount pose -> ray/sphere hit -> damage using SHWB group stats.
        ShipWeaponState ws2;
        Vec3 mountLocal{}, dirLocal{};
        CHECK(FireShipWeapon(ws2, 2, ship, mountLocal, dirLocal)); // missile group
        Vec3 muzzleW{}, dirW{};
        TransformShipMount(mountLocal, dirLocal, {0.0f, 5.0f, 0.0f}, Quat{}, muzzleW, dirW);
        CHECK(std::fabs(muzzleW.y - 5.0f) < 0.01f);
        std::vector<Vec3> tpos = {{muzzleW.x, muzzleW.y, muzzleW.z - 30.0f}};
        std::vector<float> tradii = {3.0f};
        float tMissile = 0.0f;
        const int missileHit = TestShipProjectileHit(muzzleW, dirW, ShipWeaponRange(2), tpos, tradii, tMissile);
        CHECK(missileHit == 0 && tMissile > 29.0f && tMissile < 31.0f);
        float missileDealt = 0.0f;
        CHECK(ApplyShipTargetDamage(tg, 1, ShipWeaponDamage(2), missileDealt));
        CHECK(!tg[1].alive && std::fabs(tg[1].health) < 0.01f);
    }

    // Free-walk on a moving, yaw-rotating ship stays in the ship's local frame, and the
    // seated anchor stays rigidly fixed to the seat.
    {
        PhysicsWorld pw;
        pw.SetGravity(0.0f);
        BodySettings frame;
        frame.kinematic = true;
        frame.position = {0.0f, 0.0f, 0.0f};
        frame.rotation = Quat{};
        frame.objectLayer = PhysicsWorld::kSensorObjectLayer;
        const BodyId shipBody = pw.AddBox({0.06f, 0.06f, 0.06f}, frame);
        CHECK(shipBody.IsValid());
        BodySettings floorSettings;
        floorSettings.position = {0.0f, -1.25f, 0.0f};
        const BodyId floor = pw.AddBox({4.0f, 0.1f, 12.0f}, floorSettings);
        CHECK(floor.IsValid());
        CHECK(pw.AttachToParent(floor, shipBody, {0.0f, -1.25f, 0.0f}, Quat{}));
        CharacterSettings cs;
        cs.position = {0.0f, 0.0f, 0.0f};
        const CharacterId ch = pw.AddCharacter(cs);
        CHECK(ch.IsValid());
        CHECK(pw.AttachCharacterToParent(ch, shipBody, {0.0f, 0.0f, 0.0f}, Quat{}));
        CharacterInput idleChar;
        pw.SetCharacterInput(ch, idleChar);
        CHECK(pw.MoveKinematic(shipBody, {0.0f, 0.0f, -6.0f}, {0.0f, 0.4f, 0.0f}));
        for (int i = 0; i < 30; ++i) {
            pw.StepFixed();
            MaintainShipCharacterAnchor(pw, ch, shipBody, false, {});
        }
        Vec3 lp{}, lp2{}, lp3{};
        Quat lr{};
        CHECK(pw.WorldToLocal(shipBody, pw.GetCharacterState(ch).position, Quat{}, lp, lr));
        CHECK(std::fabs(lp.x) < 0.05f && std::fabs(lp.z) < 0.05f);
        // Walk forward: local position advances while the ship keeps moving and rotating.
        CharacterInput walk;
        walk.velocity = {0.0f, 0.0f, -2.5f};
        pw.SetCharacterInput(ch, walk);
        for (int i = 0; i < 30; ++i) {
            pw.StepFixed();
            MaintainShipCharacterAnchor(pw, ch, shipBody, false, {});
        }
        CHECK(pw.WorldToLocal(shipBody, pw.GetCharacterState(ch).position, Quat{}, lp2, lr));
        CHECK(lp2.z < lp.z - 0.5f);
        // Stop walking: local position stays put on the rotating/moving ship.
        pw.SetCharacterInput(ch, idleChar);
        for (int i = 0; i < 30; ++i) {
            pw.StepFixed();
            MaintainShipCharacterAnchor(pw, ch, shipBody, false, {});
        }
        CHECK(pw.WorldToLocal(shipBody, pw.GetCharacterState(ch).position, Quat{}, lp3, lr));
        CHECK(std::fabs(lp3.x - lp2.x) < 0.1f && std::fabs(lp3.z - lp2.z) < 0.1f);
        // Seated: anchored rigidly to the seat local position.
        for (int i = 0; i < 30; ++i) {
            pw.StepFixed();
            MaintainShipCharacterAnchor(pw, ch, shipBody, true, {0.5f, 0.0f, 1.0f});
        }
        CHECK(pw.WorldToLocal(shipBody, pw.GetCharacterState(ch).position, Quat{}, lp3, lr));
        CHECK(std::fabs(lp3.x - 0.5f) < 0.05f && std::fabs(lp3.z - 1.0f) < 0.05f);
    }

    // Ragdoll::Destroy() is called from ~Ragdoll() and the top of Create(): re-Create must
    // not leak Jolt bodies or isolating layers (owned by GameWorld's physics world lifetime).
    {
        auto makeSkeleton = []() {
            static const char *kNames[11] = {"pelvis",      "spine",       "head",       "upper_arm_l",
                                             "lower_arm_l", "upper_arm_r", "lower_arm_r", "upper_leg_l",
                                             "lower_leg_l", "upper_leg_r", "lower_leg_r"};
            anim::Skeleton skeleton;
            for (int i = 0; i < 11; ++i) {
                anim::Bone b;
                b.name = kNames[i];
                b.parentIndex = -1;
                skeleton.bones.push_back(b);
            }
            return skeleton;
        };
        auto makeWorlds = []() {
            std::vector<anim::Mat4> worlds;
            for (int i = 0; i < 11; ++i)
                worlds.push_back(anim::Mat4::FromTRS({0.15f * float(i), 1.0f + 0.05f * float(i), 0.0f}, Quat{}));
            return worlds;
        };
        PhysicsWorld rw;
        CHECK(rw.LiveBodyCount() == 0u);
        Ragdoll rd;
        anim::Skeleton skel = makeSkeleton();
        std::vector<anim::Mat4> worlds = makeWorlds();
        std::string rerr;
        CHECK(rd.Create(rw, skel, worlds, rerr));
        CHECK(rd.IsValid() && rd.JointCount() == 10u && rd.ObjectLayer() != 0u);
        const uint16_t layer1 = rd.ObjectLayer();
        CHECK(rw.LiveBodyCount() == 11u);
        // Re-Create on the same object: old bodies removed, layer recycled, no growth.
        worlds = makeWorlds();
        CHECK(rd.Create(rw, skel, worlds, rerr));
        CHECK(rw.LiveBodyCount() == 11u);
        CHECK(rd.ObjectLayer() != 0u && rd.JointCount() == 10u);
        (void)layer1;
        rd.Destroy();
        CHECK(rw.LiveBodyCount() == 0u);
        CHECK(!rd.IsValid());
        worlds = makeWorlds();
        CHECK(rd.Create(rw, skel, worlds, rerr));
        CHECK(rw.LiveBodyCount() == 11u);
        rd.Destroy();
        CHECK(rw.LiveBodyCount() == 0u);
    }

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
            CHECK(frontier.stats.engineMaxPower >= 6.0f);
            CHECK(frontier.stats.shieldMaxPower >= 3.0f);
            CHECK(frontier.stats.shieldRegenRate > 0.0f);
            CHECK(frontier.stats.repairRate > 0.0f);
            CHECK(frontier.stats.engineSystemHealth > 0.0f);
            CHECK(frontier.stats.reactorSystemHealth > 0.0f);
            CHECK(frontier.weapons[0].linkedWeaponFormId != 0u && frontier.weapons[0].hullDamage > 0.0f &&
                  frontier.weapons[0].shieldDamage > 0.0f && frontier.weapons[0].fireRate > 0.0f);
            CHECK(frontier.weapons[1].linkedWeaponFormId != 0u && frontier.weapons[1].hullDamage > 0.0f &&
                  frontier.weapons[1].fireRate > 0.0f);
            CHECK(frontier.weapons[2].linkedWeaponFormId != 0u && frontier.weapons[2].hullDamage > 0.0f);
            std::printf("Retail Frontier: modules=%zu ext=%d int=%d mass=%.0f hull=%.0f crew=%.0f thrust=%.0f "
                        "reactor=%.0f shield=%.0f cargo=%.0f fuel=%.0f shwb=[%u,%u,%u] wpnDmg=[%.0f/%.0f, %.0f/%.0f, %.0f]\n",
                        frontier.modules.size(), extModules, intModules, frontier.stats.mass,
                        frontier.stats.hullHealth, frontier.stats.crewSlots, frontier.stats.engineThrust,
                        frontier.stats.reactorPower, frontier.stats.shieldCapacity, frontier.stats.cargoCapacity,
                        frontier.stats.fuel, frontier.shwb[0], frontier.shwb[1], frontier.shwb[2],
                        frontier.weapons[0].hullDamage, frontier.weapons[0].shieldDamage,
                        frontier.weapons[1].hullDamage, frontier.weapons[1].shieldDamage,
                        frontier.weapons[2].hullDamage);

            // Phase 5e: Two real retail enemy GBFM ships + SAIA NPC_ -> CSTY AI metadata.
            AssembledSpaceship scimitar, prototype;
            rerr.clear();
            CHECK(AssembleSpaceship(realPlugin, kEnemyShipEclipticScimitar01, scimitar, rerr));
            CHECK(scimitar.modules.size() == 49u);
            CHECK(scimitar.aiActorFormId == 0x00322c08u);
            CHECK(scimitar.combatStyleFormId == 0x00219446u);
            CHECK(scimitar.aiEngageOptRange >= 500.0f);
            CHECK(scimitar.weapons[0].linkedWeaponFormId != 0u && scimitar.weapons[1].linkedWeaponFormId != 0u &&
                  scimitar.weapons[2].linkedWeaponFormId != 0u);
            CHECK(AssembleSpaceship(realPlugin, kEnemyShipCfPrototype01, prototype, rerr));
            CHECK(prototype.modules.size() == 30u);
            CHECK(prototype.aiActorFormId == 0x00214d8fu);
            CHECK(prototype.combatStyleFormId == 0x0001ebf0u);
            CHECK(prototype.weapons[0].linkedWeaponFormId != 0u && prototype.weapons[1].linkedWeaponFormId != 0u);
            std::printf("Retail Enemies: Scimitar01 modules=%zu hull=%.0f shd=%.0f csty=0x%08x; "
                        "CF Prototype01 modules=%zu hull=%.0f shd=%.0f csty=0x%08x\n",
                        scimitar.modules.size(), scimitar.stats.hullHealth, scimitar.stats.shieldCapacity,
                        scimitar.combatStyleFormId, prototype.modules.size(), prototype.stats.hullHealth,
                        prototype.stats.shieldCapacity, prototype.combatStyleFormId);

            // Phase 5f: Real Frontier docking marker + orbital stations SM020_TheDen & TheEyeShip.
            const Vec3 frontierDocker = ResolveShipDockerLocal(realPlugin, frontier);
            CHECK(std::fabs(frontierDocker.y - 3.5f) < 1.0f);
            DockingStationInfo denInfo, eyeInfo;
            CHECK(ResolveDockingStation(realPlugin, kStarStationTheDen, denInfo));
            CHECK(denInfo.exteriorCellFormId == 0x00094301u && denInfo.interiorCellFormId == 0x002ab8f0u);
            CHECK(std::fabs(denInfo.dockerLocal.x - 48.10f) < 1.0f);
            CHECK(std::fabs(denInfo.interiorSpawnLocal.x - 46.0f) < 1.0f);
            CHECK(ResolveDockingStation(realPlugin, kStarStationTheEye, eyeInfo));
            CHECK(eyeInfo.exteriorCellFormId == 0x00012859u && eyeInfo.interiorCellFormId == 0x0001285bu);
            std::printf("Retail Docking: Frontier docker=(%.2f,%.2f,%.2f), TheDen ext=0x%08x int=0x%08x "
                        "spawn=(%.2f,%.2f,%.2f), TheEye ext=0x%08x int=0x%08x\n",
                        frontierDocker.x, frontierDocker.y, frontierDocker.z, denInfo.exteriorCellFormId,
                        denInfo.interiorCellFormId, denInfo.interiorSpawnLocal.x, denInfo.interiorSpawnLocal.y,
                        denInfo.interiorSpawnLocal.z, eyeInfo.exteriorCellFormId, eyeInfo.interiorCellFormId);

            // Phase 5g: Retail PNDT surface gravity + CNAM landing worldspace resolution.
            StarMap retailMap = StarMap::Build(realPlugin);
            auto findBody = [&](const char *sysEdid, const char *plEdid) -> const StarMapPlanet * {
                const int si = retailMap.FindSystem(sysEdid);
                if (si < 0) return nullptr;
                for (const StarMapPlanet &pl : retailMap.systems[size_t(si)].planets) {
                    if (pl.editorId == plEdid) return &pl;
                }
                return nullptr;
            };
            const StarMapPlanet *jemisonPl = findBody("AlphaCentauriStar", "JemisonPlanetData");
            const StarMapPlanet *lunaPl = findBody("SolStar", "LunaPlanetData");
            const StarMapPlanet *akilaPl = findBody("CheyenneStar", "AkilaPlanetData");
            const StarMapPlanet *voliiPl = findBody("VoliiStar", "VoliiAlphaPlanetData");
            CHECK(jemisonPl && std::fabs(jemisonPl->surfaceGravityG - 0.91f) < 0.02f);
            CHECK(lunaPl && std::fabs(lunaPl->surfaceGravityG - 0.17f) < 0.02f);
            CHECK(akilaPl && std::fabs(akilaPl->surfaceGravityG - 1.51f) < 0.02f);
            CHECK(voliiPl && std::fabs(voliiPl->surfaceGravityG - 1.47f) < 0.02f);
            if (jemisonPl != nullptr) {
                const PlanetLandingInfo jemLand = ResolvePlanetLandingSite(realPlugin, *jemisonPl);
                CHECK(jemLand.canLand && jemLand.cellFormId != 0u);
                CHECK(std::fabs(jemLand.gravityMps2 - (-9.81f * jemisonPl->surfaceGravityG)) < 0.05f);
                std::printf("Retail Landing: Jemison cell=%s (0x%08x) grav=%.2fg (%.2f m/s2)\n",
                            jemLand.cellEditorId.c_str(), jemLand.cellFormId, jemLand.surfaceGravityG,
                            jemLand.gravityMps2);
            }
        } else {
            std::printf("Retail Starfield.esm load skipped: %s\n", rerr.c_str());
        }
    }

    // Phase 4 interactive input smoke: V camera toggle, C/E seat toggle, X dampeners, G/LMB/RMB fire.
    {
        ShipRuntime rt;
        CHECK(!rt.piloting && rt.thirdPerson && rt.dampeners);
        CHECK(ClassifyShipControlKey(rt, 'e', false) == ShipControlAction::None);
        CHECK(ClassifyShipControlKey(rt, 'e', true) == ShipControlAction::ToggleSeat);
        CHECK(ClassifyShipControlKey(rt, 'c', false) == ShipControlAction::ToggleSeat);
        CHECK(ClassifyShipControlKey(rt, 'v', false) == ShipControlAction::None);
        CHECK(ClassifyShipControlKey(rt, 'g', false) == ShipControlAction::None);
        // Seat toggle mirrors main's setSeated(!rt.piloting).
        rt.piloting = !rt.piloting;
        CHECK(rt.piloting);
        int fireMask = 0;
        const ShipControlAction cam = ClassifyShipControlKey(rt, 'v', false);
        CHECK(cam == ShipControlAction::ToggleCamera);
        ApplyShipControlAction(rt, cam, fireMask);
        CHECK(!rt.thirdPerson);
        ApplyShipControlAction(rt, cam, fireMask);
        CHECK(rt.thirdPerson);
        const ShipControlAction damp = ClassifyShipControlKey(rt, 'x', false);
        CHECK(damp == ShipControlAction::ToggleDampeners);
        ApplyShipControlAction(rt, damp, fireMask);
        CHECK(!rt.dampeners);
        const ShipControlAction missile = ClassifyShipControlKey(rt, 'g', false);
        CHECK(missile == ShipControlAction::QueueMissile);
        ApplyShipControlAction(rt, missile, fireMask);
        CHECK(fireMask == 4);
        // LMB/RMB hold-to-fire bits; UI mouse capture suppresses held buttons but keeps queued G.
        CHECK(ResolveShipHoldFireMask(0, true, false, false) == 1);
        CHECK(ResolveShipHoldFireMask(0, false, true, false) == 2);
        CHECK(ResolveShipHoldFireMask(0, true, true, false) == 3);
        CHECK(ResolveShipHoldFireMask(fireMask, true, true, false) == 7);
        CHECK(ResolveShipHoldFireMask(fireMask, true, true, true) == 4);
        const ShipControlAction seat = ClassifyShipControlKey(rt, 'c', false);
        CHECK(seat == ShipControlAction::ToggleSeat);
        CHECK(ClassifyShipControlKey(rt, 'j', false) == ShipControlAction::GravJump);
        rt.piloting = !rt.piloting; // setSeated(false)
        CHECK(!rt.piloting);
        CHECK(ClassifyShipControlKey(rt, 'v', false) == ShipControlAction::None);
        CHECK(ClassifyShipControlKey(rt, 'j', false) == ShipControlAction::None);
        std::printf("Phase4 ship input smoke: V/C/E/X/G/J + LMB/RMB hold-to-fire ok\n");
    }

    // Phase 5c: Grav Jump range, fuel cost, spool timing, and backdrop visuals.
    {
        StarMap map;
        StarMapSystem sol;
        sol.formId = 0x5e5cb;
        sol.systemId = 0;
        sol.editorId = "SolStar";
        sol.name = "SOL";
        sol.parsecPosition = {5e-6f, 0.0f, 0.0f};
        sol.hasPosition = true;
        sol.sunColor = {1.0f, 0.96f, 0.88f, 1.0f};
        sol.hasSunColor = true;
        StarMapPlanet earth;
        earth.name = "Earth";
        earth.type = "Rock";
        sol.planets.push_back(earth);

        StarMapSystem alpha;
        alpha.formId = 0x5e60a;
        alpha.systemId = 71456;
        alpha.editorId = "AlphaCentauriStar";
        alpha.name = "Alpha Centauri";
        alpha.parsecPosition = {-0.495203f, -0.414084f, -1.156625f};
        alpha.hasPosition = true;
        alpha.sunColor = {0.82f, 0.90f, 1.0f, 1.0f};
        alpha.hasSunColor = true;
        StarMapPlanet jemison;
        jemison.name = "Jemison";
        jemison.type = "Ice G.";
        alpha.planets.push_back(jemison);

        StarMapSystem farSys;
        farSys.formId = 0x99999;
        farSys.systemId = 99999;
        farSys.editorId = "FarStar";
        farSys.name = "Far Star";
        farSys.parsecPosition = {30.0f, 0.0f, 0.0f};
        farSys.hasPosition = true;

        map.systems.push_back(sol);
        map.systems.push_back(alpha);
        map.systems.push_back(farSys);

        const float distLy = StarSystemDistanceLy(sol, alpha);
        CHECK(std::fabs(distLy - 4.32015f) < 0.01f);

        SpaceshipStats st;
        st.mass = 359.0f;
        st.gravJumpThrust = 13.0f;
        st.gravJumpMaxPower = 8.0f;
        st.fuel = 50.0f;

        CHECK(MaxGravJumpRangeLy(st, 0) == 0.0f);
        CHECK(MaxGravJumpRangeLy(st, 4) > 20.0f);
        CHECK(GravJumpSpoolDuration(8) < GravJumpSpoolDuration(1));

        // 0 GRV pips blocked
        const GravJumpPlan noPower = EvaluateGravJump(map, 0, 1, st, 50.0f, 0);
        CHECK(!noPower.canJump);
        // Same system blocked
        const GravJumpPlan sameSys = EvaluateGravJump(map, 0, 0, st, 50.0f, 4);
        CHECK(!sameSys.canJump);
        // Out of range blocked
        const GravJumpPlan outRange = EvaluateGravJump(map, 0, 2, st, 50.0f, 4);
        CHECK(!outRange.canJump);
        // Low fuel blocked
        const GravJumpPlan lowFuel = EvaluateGravJump(map, 0, 1, st, 0.5f, 4);
        CHECK(!lowFuel.canJump);
        // Valid jump Sol -> Alpha Centauri
        const GravJumpPlan validPlan = EvaluateGravJump(map, 0, 1, st, 50.0f, 4);
        CHECK(validPlan.canJump && std::fabs(validPlan.fuelCost - distLy * kGravJumpFuelPerLy) < 0.01f);

        ShipRuntime rt;
        ApplySystemOrbitVisuals(rt, map, 0, 0);
        rt.remainingFuel = 50.0f;
        CHECK(rt.currentSystemName == "SOL" && rt.currentPlanetName == "Earth");
        std::string reason;
        CHECK(StartGravJump(rt, map, 1, 0, st, 4, &reason));
        CHECK(rt.gravJumping && rt.gravSpoolDuration > 0.0f);
        std::string arrived;
        bool jumped = false;
        for (int i = 0; i < 400; ++i) {
            if (StepGravJump(rt, map, 0.02f, &arrived)) {
                jumped = true;
                break;
            }
        }
        CHECK(jumped);
        CHECK(!rt.gravJumping && rt.gravJumpCount == 1);
        CHECK(arrived == "Alpha Centauri" && rt.currentSystemName == "Alpha Centauri");
        CHECK(rt.currentPlanetName == "Jemison");
        CHECK(std::fabs(rt.remainingFuel - (50.0f - validPlan.fuelCost)) < 0.01f);
        CHECK(rt.gravWarpEffect > 0.9f);
        CHECK(rt.spaceSunColor[2] > rt.spaceSunColor[0]); // blue-tinted Alpha Centauri SUNP
        CHECK(rt.spacePlanetColor[2] > rt.spacePlanetColor[0]); // Ice G. tint
        for (int i = 0; i < 60; ++i)
            StepGravJump(rt, map, 0.02f, nullptr);
        CHECK(rt.gravWarpEffect == 0.0f);
    }

    // Phase 5d: Reactor power distribution, WEAP stats, shield absorb/regen delay & subsystem damage.
    {
        SpaceshipStats st;
        st.mass = 359.0f;
        st.hullHealth = 365.0f;
        st.shieldCapacity = 310.0f;
        st.shieldMaxPower = 3.0f;
        st.shieldRegenRate = 0.10f;
        st.shieldRegenRateNonCombat = 0.20f;
        st.engineThrust = 8190.0f;
        st.engineMaxPower = 6.0f;
        st.reactorPower = 14.0f;
        st.repairRate = 1.15f;
        st.gravJumpMaxPower = 8.0f;
        st.weaponMaxPower[0] = 6.0f;
        st.weaponMaxPower[1] = 4.0f;
        st.weaponMaxPower[2] = 4.0f;
        st.engineSystemHealth = 116.0f;
        st.shieldSystemHealth = 50.0f;
        st.gravDriveSystemHealth = 52.0f;
        st.reactorSystemHealth = 23.0f;
        st.weaponSystemHealth[0] = 90.0f;
        st.weaponSystemHealth[1] = 50.0f;
        st.weaponSystemHealth[2] = 50.0f;

        ShipRuntime rt;
        rt.hull = st.hullHealth;
        rt.shield = st.shieldCapacity;
        InitializeShipPower(st, rt.power, rt.subsystems);
        CHECK(AllocatedPowerPips(rt.power) == 14);
        CHECK(AvailablePowerPips(rt.power, rt.subsystems) == 0);
        // Key classification for 1..6 and Shift+1..6.
        int slot = -1, delta = 0;
        CHECK(ClassifyShipPowerKey('1', false, slot, delta) && slot == kSubWeapon0 && delta == 1);
        CHECK(ClassifyShipPowerKey('4', true, slot, delta) && slot == kSubEngine && delta == -1);
        CHECK(!ClassifyShipPowerKey('7', false, slot, delta));

        // Remove 2 GRV pips and allocate 2 to ENG.
        CHECK(AdjustSubsystemPower(rt.power, rt.subsystems, kSubGravDrive, -2));
        CHECK(AvailablePowerPips(rt.power, rt.subsystems) == 2);
        CHECK(AdjustSubsystemPower(rt.power, rt.subsystems, kSubEngine, 2));
        CHECK(AvailablePowerPips(rt.power, rt.subsystems) == 0);

        // Shield absorb + 8s damaged delay.
        CHECK(!ApplyShipDamage(rt, st, 120.0f, 120.0f, kSubEngine));
        CHECK(std::fabs(rt.shield - 190.0f) < 0.01f);
        CHECK(std::fabs(rt.hull - 365.0f) < 0.01f);
        CHECK(std::fabs(rt.shieldRegenDelay - kShieldRegenDelayDamagedSec) < 0.01f);
        // Shield does NOT regen while delay remains.
        TickShipSystems(rt, st, 5.0f, true);
        CHECK(std::fabs(rt.shield - 190.0f) < 0.01f);
        // After remaining 3s + 2s regen, shield recharges at 10%/s scaled by SHD pips.
        TickShipSystems(rt, st, 5.0f, true);
        CHECK(rt.shield > 190.0f);

        // Shield break -> 15s delay + overflow into hull + engine damage trims ENG pips.
        const int engBefore = rt.power.pips[kSubEngine];
        CHECK(!ApplyShipDamage(rt, st, 320.0f, 320.0f, kSubEngine));
        CHECK(rt.shield == 0.0f);
        CHECK(rt.hull < 365.0f && rt.hull > 100.0f);
        CHECK(std::fabs(rt.shieldRegenDelay - kShieldRegenDelayDestroyedSec) < 0.01f);
        CHECK(rt.subsystems.health[kSubEngine] < 116.0f);
        // Heavy engine hit drops max pips and reclaims excess.
        ApplyShipDamage(rt, st, 120.0f, 0.0f, kSubEngine);
        CHECK(rt.power.pips[kSubEngine] <= engBefore);
        CHECK(EffectiveEngineThrustRatio(rt) < 1.0f);

        // Unpowered weapon cooldown rate is 0; powered is > 0.35.
        rt.power.pips[kSubWeapon0] = 0;
        CHECK(EffectiveWeaponCooldownRate(rt, 0) == 0.0f);
        rt.power.pips[kSubWeapon1] = 2;
        CHECK(EffectiveWeaponCooldownRate(rt, 1) > 0.5f);

        // Reactor damage shrinks effective reactor capacity and trims excess pips.
        rt.subsystems.health[kSubReactor] = 10.0f;
        ReclaimExcessPowerPips(rt.power, rt.subsystems);
        CHECK(AllocatedPowerPips(rt.power) <= EffectiveReactorCapacity(rt.power, rt.subsystems));
        // Fatal damage marks ship destroyed.
        CHECK(ApplyShipDamage(rt, st, 1000.0f, 0.0f, -1));
        CHECK(rt.destroyed && rt.hull == 0.0f);
    }

    // Phase 5e: Synthetic enemy ship AI pursuit/orbit/firing, target lock, and subsystem targeting.
    {
        AssembledSpaceship bp;
        bp.templateFormId = kEnemyShipEclipticScimitar01;
        bp.editorId = "TestEnemyScimitar";
        bp.fullName = "Ecliptic Scimitar";
        bp.stats.mass = 700.0f;
        bp.stats.hullHealth = 300.0f;
        bp.stats.shieldCapacity = 150.0f;
        bp.stats.engineThrust = 14000.0f;
        bp.stats.reactorPower = 18.0f;
        bp.stats.maxForwardSpeed = 140.0f;
        bp.aiEngageMinRange = 500.0f;
        bp.aiEngageOptRange = 2000.0f;
        bp.aiEngageMaxRange = 6000.0f;
        bp.weapons[0].moduleFormId = 0x100u;
        bp.weapons[0].hullDamage = 15.0f;
        bp.weapons[0].shieldDamage = 30.0f;
        bp.weapons[0].fireRate = 4.0f;

        ShipEnemy en;
        InitializeEnemyShipState(en, bp, {0.0f, 0.0f, -200.0f}, Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, 3.14159f));
        CHECK(en.alive && en.hull == 300.0f && en.shield == 150.0f);

        ShipFlightInput aiFar;
        int fireFar = 0;
        ComputeEnemyShipAiInput(en, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, 1.0f / 60.0f, aiFar, fireFar);
        CHECK(aiFar.forward > 0.5f && fireFar != 0); // pursues & fires when nose aimed toward player

        ShipFlightInput aiClose;
        int fireClose = 0;
        en.flight.position = {0.0f, 0.0f, -20.0f};
        ComputeEnemyShipAiInput(en, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, 1.0f / 60.0f, aiClose, fireClose);
        CHECK(aiClose.forward < 0.0f); // breaks off inside minimum range

        // Shield absorb -> hull overflow -> engine disable -> kill.
        CHECK(!ApplyEnemyShipDamage(en, 150.0f, 150.0f, kSubEngine));
        CHECK(en.shield == 0.0f && en.hull == 300.0f);
        CHECK(!ApplyEnemyShipDamage(en, 160.0f, 0.0f, kSubEngine));
        CHECK(en.enginesDisabled && en.alive);
        CHECK(ApplyEnemyShipDamage(en, 300.0f, 0.0f, -1));
        CHECK(!en.alive);

        // Target & subsystem cycle keys.
        ShipRuntime rt;
        rt.piloting = true;
        rt.enemies.push_back(en);
        ShipEnemy en2;
        InitializeEnemyShipState(en2, bp, {20.0f, 0.0f, -90.0f}, Quat{});
        rt.enemies.push_back(en2);
        rt.lockedEnemyIndex = 0;
        int fm = 0;
        CHECK(ClassifyShipControlKey(rt, 't', false) == ShipControlAction::CycleTarget);
        ApplyShipControlAction(rt, ShipControlAction::CycleTarget, fm);
        CHECK(rt.lockedEnemyIndex == 1);
        CHECK(ClassifyShipControlKey(rt, 'y', false) == ShipControlAction::CycleSubsystem);
        ApplyShipControlAction(rt, ShipControlAction::CycleSubsystem, fm);
        CHECK(rt.targetedSubsystem == kSubShield);
    }

    // Phase 5f: Synthetic docking range, hostile-disable boarding gate, dock alignment & undock.
    {
        ShipRuntime rt;
        rt.piloting = true;
        rt.dockerLocal = {0.0f, 3.5f, 0.0f};
        rt.flight.position = {0.0f, 0.0f, 0.0f};

        DockingTarget station;
        station.name = "SM020_TheDen";
        station.gbfmFormId = kStarStationTheDen;
        station.exteriorCellFormId = 0x00094301u;
        station.interiorCellFormId = 0x002ab8f0u;
        station.position = {0.0f, 5.0f, -250.0f};
        station.dockerLocal = {0.0f, 0.0f, 0.0f};
        station.isStation = true;
        station.boardable = true;
        rt.dockingTargets.push_back(station);

        std::string reason;
        // Too far (>180m) blocked.
        CHECK(!CanDockWithTarget(rt, rt.dockingTargets[0], 180.0f, &reason));
        CHECK(FindNearestDockingTarget(rt, 180.0f) == -1);
        // Move within range -> dock allowed.
        rt.dockingTargets[0].position = {0.0f, 5.0f, -90.0f};
        CHECK(CanDockWithTarget(rt, rt.dockingTargets[0], 180.0f, &reason));
        CHECK(FindNearestDockingTarget(rt, 180.0f) == 0);

        // Live GameWorld dock + undock latch.
        GameWorld dw;
        BodySettings bs;
        bs.kinematic = true;
        bs.objectLayer = PhysicsWorld::kSensorObjectLayer;
        dw.shipRuntime.active = true;
        dw.shipRuntime.piloting = true;
        dw.shipRuntime.body = dw.physics.AddBox({0.06f, 0.06f, 0.06f}, bs);
        dw.shipRuntime.dockerLocal = {0.0f, 3.5f, 0.0f};
        dw.shipRuntime.dockingTargets.push_back(rt.dockingTargets[0]);
        CHECK(DockShipToTarget(dw, 0, &reason));
        CHECK(dw.shipRuntime.docked && dw.shipRuntime.dockedInteriorCellId == 0x002ab8f0u);
        const Vec3 wd = ShipWorldDocker(dw.shipRuntime);
        const Vec3 td = DockingTargetWorldDocker(dw.shipRuntime.dockingTargets[0]);
        CHECK(std::fabs(wd.x - td.x) < 0.05f && std::fabs(wd.z - td.z) < 0.05f);
        CHECK(UndockShip(dw));
        CHECK(!dw.shipRuntime.docked);
        CHECK(ClassifyShipControlKey(dw.shipRuntime, 'r', false) == ShipControlAction::DockOrBoard);
        CHECK(ClassifyShipControlKey(dw.shipRuntime, 'u', false) == ShipControlAction::Undock);
    }

    // Phase 5g: Synthetic PNDT gravity -> PhysicsWorld::SetGravity & landing/gas-giant guards.
    {
        EsmPlugin syn;
        EsmCell spaceport;
        spaceport.formId = 0x50001u;
        spaceport.editorId = "SyntheticSpaceport";
        spaceport.worldspaceFormId = 0x9001u;
        spaceport.refs.push_back(EsmRef{});
        syn.cells.push_back(spaceport);

        StarMapPlanet moon;
        moon.name = "Luna";
        moon.type = "Barren";
        moon.surfaceGravityG = 0.17f;
        PhysicsWorld gravPw;
        const float applied = ApplyPlanetGravity(gravPw, moon);
        CHECK(std::fabs(applied - (-9.81f * 0.17f)) < 0.01f);
        CHECK(std::fabs(gravPw.Gravity() - (-9.81f * 0.17f)) < 0.01f);

        StarMapPlanet gasGiant;
        gasGiant.name = "Olivas";
        gasGiant.type = "Gas G.";
        const PlanetLandingInfo gasInfo = ResolvePlanetLandingSite(syn, gasGiant);
        CHECK(!gasInfo.canLand && gasInfo.isGasGiant);

        StarMapPlanet jemison;
        jemison.name = "Jemison";
        jemison.type = "Rock";
        jemison.surfaceGravityG = 0.91f;
        jemison.landingWorldspaceFormId = 0x9001u;
        jemison.landingWorldspaceFormIds = {0x9001u};
        const PlanetLandingInfo jemInfo = ResolvePlanetLandingSite(syn, jemison);
        CHECK(jemInfo.canLand && jemInfo.cellFormId == 0x50001u);
        CHECK(std::fabs(jemInfo.gravityMps2 - (-9.81f * 0.91f)) < 0.01f);

        ShipRuntime rt;
        rt.piloting = true;
        CHECK(ClassifyShipControlKey(rt, 'l', false) == ShipControlAction::LandOrTakeoff);
    }

    PhysicsWorld::ShutdownJolt();
    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
