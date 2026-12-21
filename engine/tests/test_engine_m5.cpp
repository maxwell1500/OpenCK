// Standalone M5 test (no QtTest): Recast/Detour navmesh, NpcAgent states + Jolt LOS,
// and audio decoding (WAV PCM16 + OGG Vorbis via stb_vorbis) / AudioEngine.
#include "ai/NavMesh.hpp"
#include "ai/NpcAgent.hpp"
#include "audio/AudioEngine.hpp"
#include "PhysicsWorld.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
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

// Generated 0.15 s 440 Hz mono 8 kHz Vorbis fixture (ffmpeg libvorbis) used to exercise stb_vorbis.
const char *kOggToneHex =
    "4f67675300020000000000000000d833fc1f000000008908e4c7011e01766f726269730000000001401f000000000000b036"
    "00000000000099014f67675300000000000000000000d833fc1f01000000d9fa97e40b3fffffffffffffffffffb503766f72"
    "6269730c0000004c61766636322e332e313030010000001f000000656e636f6465723d4c61766336322e31312e313030206c"
    "6962766f726269730105766f726269731242435601000001000c5214212519534a630895525229051d63505b471d63d43946"
    "21641053884919a57b4f2a95584ac811525829451d534c534995529629451d631453482153d63165a173144b864909256c4d"
    "ae74164be899639631461d63ce5a4a9d63d631451d63525249a173183a662564143a46c5e8627c303a95a24228bec7de52e9"
    "2d858a5b8abdd71a53eb2d84184b69c1086173edb5d5dc4a6ac518638c31c6c5e2532882d090550000010000400401424356"
    "01000a0000c2500c455180d0905500400600800014457114c7711c479224cb024243560100400000020000288ee128922349"
    "92645996655996a67996a8b9aa2ffbae2eebaeedeaba0e8486ac0400c8000018862187de49cc90539049262955cc3908a1f5"
    "0e39e51464d252c698628c51ce90530c31053186d0298510d44e39a50c220843489d64ce204b3de8e062e738101ab2220088"
    "0200008c418c21c690730c4a0621728e49c82044ce39299d944c4a28adb49649092d95d622e79c944e4a26a5b41652cba494"
    "d6422b050000043800000458088586ac0800a20000108390524829c494624e318794528e29c79052cc39c598728c31e82054"
    "cc31c81c844829c518734e39e620640c2ae61c840c32010000010e0000011642a1212b02803801008324699aa569a268699a"
    "287aa6a8aaa228aaaae579a6e999a6aa7aa2a9aaa6aabaaea9aaae6c799e697aa6a8aa9e29aaaaa9aaae6baaaaeb8aaa6acb"
    "a6abdab6e9aab6eccab26ebbb2acdb9eaacab6a9bab26eaaae6dbbb26cebae2cdbbae479aaea99a6eb7aa6e9baaaebdab2ea"
    "bab2ed99a6eb8aaa2bdba6ebcab2ebcab6adcab2ae6ba6e9baa2abdaaea9bab2edcaae6dbbb2acfba6ebeab6eacabaaecab2"
    "eedbb6aefbb2ad0bbbe8bab6aecaaeaeabb2acebb22debb66cdb42c9f354d5334dd7f54cd37555d7b56dd5756d5b334dd735"
    "5d579645d57565d595755d75655bf74cd3754d579565d35565599565dd7665579745d7b56d55967d5d75655f976dddf76559"
    "d77dd375755b9565db576559f7655df78559b77ddd53555b375d57d74dd7d57d5bd77d61b66ddf175d57d755d9d685559675"
    "dfd67d6598759d30baaeaeabb6ecebaa2cebbeaeebc630ebba30acba6dfcaead0bc3abebc6b1ebbeaedcbe8f6adbbef0eab6"
    "31bcba6e1cbbb01bbfedfbc6b1a9aa6d9baeabeba62bebba6cebbe6febba718caeabebaa2cfbbaeacabe6febbaf0ebbe2f0c"
    "a3ebeaba2acbbab0dab2afcbba2e0cbbae1bc36adbc2eedaba70ccb22e0cb7ef2bc7af0b43d5b685e1d575a3abdbc66f0bc3"
    "d23776be000080010700800013ca40a1212b02803801000621081563102ac6208410520a21a454310621630e4ac61c94104a"
    "492194d22ac620648e49c81c93104a68a994d04a28a5a5504a4ba194d6526a2da6d45a0ca1b4144a69ad94d25a6a29b6d452"
    "6c15631032e7a4648e4928a5b4564a6929734c4ac6a0a40e422aa5a4d24a49ad65ce49c9a0a3d23948a9a4d25249a9b5504a"
    "6ba194d64a4ab1a5d24a6dadc51a4a692da4d25a49a9b5d4526dadb55a23c620648c41c99c93524a49a994d25ae69c940e3a"
    "2a9983924a29a9959252ac9893d2412825838c4a49a5b5924a2ba194d64a4ab185525a6badd598524b3594925a49a9c5504a"
    "6badb51a532b358550520ba5b4164a69adb5566b6a2db650426ba1a4164b2a31b516636dadc5184a69ada4125b29a9c5165b"
    "8dadb558534b359692626cadd5d84a2d39d65a6b4a2dd6d2528cadb5985b4cb9c5586b0d25b4164a69ad94d25a4aadc5d65a"
    "ada194d64a2ab195925a6cadd5d85a8c3594d2622929b5904a6cadb5585b6c35a696626cb1d558528b31c658734bb5d5945a"
    "8badb5584b2b35c6186b6e35e5520000c080030040800965a0d090950040140000600c638c41681472cc39298d52ce392725"
    "730e42082965ce410821a5ce3908a5b4d43907a19494422929a5145b2825a5d65a2c0000a0c0010020c0064d89c5010a0d59"
    "090044010020c628c51884c620a51883d018a31463102aa518730e42a51463ce41c81873ce41291963ce41272584104229a5"
    "84104228a5940200000a1c0000026cd094581ca0d090150140140000600c620c31862074523a2911844c4a27a591125a0b29"
    "65964a8a25c6cc5a89adc4d84809ad85d6326b25c6d26246adc458622a0000ecc00100ecc04228346425009007004018a314"
    "63ce39671062cc390821340831e61c84102ac69c730e42081563ce39072184ce39e720841042e79c73104208a183104208a5"
    "94d241082184524ae92084104229a574104208a194520a00002a70000008b05164738291a0424356020079000080314a3927"
    "25a54629c620a4145ba3146310526aad620c424aadc558310621a5d662ec20a4d45a8cb57610526a2dc65a434aadc5586bce"
    "21a5d662ac35d7d45a8cb5e6dc7b6a2dc65a73ceb90000dc050700b0031b45362718092a346425009007004020a414638c39"
    "8794628c31e79c434a31c69873ce29c61873ce39e714638c39e79c738c31e79c73ce39c69873ce39e79c73ce39e7a0839039"
    "e79c73d041e89c73ce39082174ce39e71c84100a00002a70000008b05164738291a04243560200e10000803194524a29a594"
    "524aa8a394524a29a594520221a594524a29a594524a29a594524a29a594524a29a594524a29a594524a29a594524a29a594"
    "524a29a594524a29a594524a29a594524a29a594524a29a594524a29a594524a29a594524a29a594524a29a594524a29a594"
    "524a29a594524a29a594524a29a594524a2995524a29a594524a29a594524a29a50020df0a0700ff071b6758493a2b1c0d2e"
    "34642500100e000018c318848c392725a5863108a5744e4a4925358c4128a57312524a2983d05a6aa5a4d2524a198494620b"
    "2195945a0aa5b4566b29a9b594522829c51a4b4aa9a5d632e724a4925a4badb6983907a5a4d65a6aadc510424ab1b5d6526b"
    "b175525249adb5d65a6d2da4945a6b2dc6d6626c25a5965a6ba9c5d65a4ca9b5165b4b2dc6d6624badc5d8628b31c61a0b00"
    "e06e70008048b0718695a4b3c2d1e0424356020021010004324a39e79c8310420821528a31e7a08310420821444a31e69c83"
    "10420821848c31e72084104208a1949031e61c841042082184523ae72084504a09a594524ae71c84104208a594524a092184"
    "104228a594524a292184104a29a594524a292584104228a594524a29a584104228a594524a29a594104228a594524a29a594"
    "124208a194524a29a594524208a594524a29a594524a282184524a29a594524a092594524a29a594524a292194524a29a594"
    "524a29a5000080030700800023e824a3ca226c34e1c203100000000200024c008101828251080284110800000000000800f8"
    "0000480a80888868e60c0e10121416181a1c1e202224000000000000000000000000044f6767530004b004000000000000d8"
    "33fc1f0200000014f611a7061210101111149e989975e50dec2b000000a2a2d28c8dbf00a69999b3935700b0050000000088"
    "7009a2999975e51500280000000080b05200a69999b3935700d00500000000c8e69d02a699997327af00e00a00000060821c"
    "3017924eadd639af00e006000080756414f1f4d12b00"
;

std::vector<uint8_t> HexToBytes(const std::string &hex)
{
    std::vector<uint8_t> out;
    out.reserve(hex.size() / 2);
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        const int hi = nibble(hex[i]);
        const int lo = nibble(hex[i + 1]);
        if (hi < 0 || lo < 0)
            return {};
        out.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return out;
}

void AddQuad(std::vector<Vec3> &verts, std::vector<uint32_t> &indices, Vec3 a, Vec3 b, Vec3 c, Vec3 d)
{
    const uint32_t base = static_cast<uint32_t>(verts.size());
    verts.push_back(a);
    verts.push_back(b);
    verts.push_back(c);
    verts.push_back(d);
    indices.push_back(base);
    indices.push_back(base + 1);
    indices.push_back(base + 2);
    indices.push_back(base);
    indices.push_back(base + 2);
    indices.push_back(base + 3);
}

void AddBox(std::vector<Vec3> &verts, std::vector<uint32_t> &indices, Vec3 mn, Vec3 mx)
{
    const uint32_t base = static_cast<uint32_t>(verts.size());
    verts.push_back({mn.x, mn.y, mn.z}); // 0
    verts.push_back({mx.x, mn.y, mn.z}); // 1
    verts.push_back({mx.x, mx.y, mn.z}); // 2
    verts.push_back({mn.x, mx.y, mn.z}); // 3
    verts.push_back({mn.x, mn.y, mx.z}); // 4
    verts.push_back({mx.x, mn.y, mx.z}); // 5
    verts.push_back({mx.x, mx.y, mx.z}); // 6
    verts.push_back({mn.x, mx.y, mx.z}); // 7
    auto face = [&](uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
        indices.push_back(base + a);
        indices.push_back(base + b);
        indices.push_back(base + c);
        indices.push_back(base + a);
        indices.push_back(base + c);
        indices.push_back(base + d);
    };
    // Outward-facing quads (CCW seen from outside).
    face(0, 3, 2, 1); // -Z
    face(4, 5, 6, 7); // +Z
    face(0, 4, 7, 3); // -X
    face(1, 2, 6, 5); // +X
    face(0, 1, 5, 4); // -Y
    face(3, 7, 6, 2); // +Y
}

constexpr float kWallMinX = -0.3f;
constexpr float kWallMaxX = 0.3f;
constexpr float kWallMinZ = -4.0f;
constexpr float kWallMaxZ = 4.0f;
constexpr float kWallMinY = 0.0f;
constexpr float kWallMaxY = 3.0f;

void BuildArena(std::vector<Vec3> &verts, std::vector<uint32_t> &indices)
{
    verts.clear();
    indices.clear();
    // 20 x 20 m floor at y = 0, winding gives +Y normals.
    AddQuad(verts, indices, {-10, 0, -10}, {-10, 0, 10}, {10, 0, 10}, {10, 0, -10});
    // Central wall x in [-0.3, 0.3], y in [0, 3], z in [-4, 4].
    AddBox(verts, indices, {kWallMinX, kWallMinY, kWallMinZ}, {kWallMaxX, kWallMaxY, kWallMaxZ});
}

bool SegmentIntersectsRect2D(Vec3 a, Vec3 b, float minX, float maxX, float minZ, float maxZ)
{
    const float dx = b.x - a.x;
    const float dz = b.z - a.z;
    float tMin = 0.0f, tMax = 1.0f;
    auto edge = [&](float p, float q) -> bool {
        if (std::fabs(p) < 1.0e-9f)
            return q >= 0.0f;
        const float r = q / p;
        if (p < 0.0f) {
            if (r > tMax) return false;
            tMin = std::max(tMin, r);
        } else {
            if (r < tMin) return false;
            tMax = std::min(tMax, r);
        }
        return tMin <= tMax;
    };
    // Use strict interior by shrinking the rect slightly so touching at the clearance boundary is not a hit.
    const float eps = 1.0e-3f;
    return edge(-dx, a.x - (minX + eps)) && edge(dx, (maxX - eps) - a.x) &&
           edge(-dz, a.z - (minZ + eps)) && edge(dz, (maxZ - eps) - a.z);
}

bool PathAvoidsWall(const std::vector<Vec3> &path)
{
    for (const Vec3 &p : path) {
        if (p.x > kWallMinX && p.x < kWallMaxX && p.z > kWallMinZ && p.z < kWallMaxZ)
            return false;
    }
    for (size_t i = 0; i + 1 < path.size(); ++i) {
        if (SegmentIntersectsRect2D(path[i], path[i + 1], kWallMinX, kWallMaxX, kWallMinZ, kWallMaxZ))
            return false;
    }
    return true;
}

float MaxAbsZ(const std::vector<Vec3> &path)
{
    float m = 0.0f;
    for (const Vec3 &p : path) m = std::max(m, std::fabs(p.z));
    return m;
}

void TestNavMesh()
{
    std::vector<Vec3> verts;
    std::vector<uint32_t> indices;
    BuildArena(verts, indices);

    NavMeshConfig cfg;
    NavMesh nav;
    std::string error;
    const bool baked = nav.Bake(verts, indices, cfg, &error);
    CHECK(baked);
    if (!baked) {
        std::fprintf(stderr, "navmesh bake error: %s\n", error.c_str());
        return;
    }
    CHECK(nav.IsBaked());
    CHECK(nav.IsPointWalkable({-5, 0, 0}));
    CHECK(nav.IsPointWalkable({5, 0, 0}));
    CHECK(!nav.IsPointWalkable({0, 0, 0}));   // inside the wall footprint
    CHECK(!nav.IsPointWalkable({20, 0, 0}));  // outside the floor

    // Path across the wall must detour around one of its ends.
    std::vector<Vec3> path;
    error.clear();
    const bool found = nav.FindPath({-5, 0, 0}, {5, 0, 0}, path, &error);
    CHECK(found);
    if (!found)
        std::fprintf(stderr, "FindPath error: %s\n", error.c_str());
    CHECK(path.size() >= 3);
    CHECK(PathAvoidsWall(path));
    CHECK(MaxAbsZ(path) > 4.0f);
    if (!path.empty()) {
        CHECK_NEAR(path.front().x, -5.0f, 0.25f);
        CHECK_NEAR(path.front().z, 0.0f, 0.25f);
        CHECK_NEAR(path.back().x, 5.0f, 0.25f);
        CHECK_NEAR(path.back().z, 0.0f, 0.25f);
    }

    // Detour navmesh raycast reports the wall boundary hit before the end, and clear when going around.
    NavRaycastHit hit;
    CHECK(nav.Raycast({-5, 0, 0}, {5, 0, 0}, hit));
    CHECK(hit.blocked);
    CHECK(hit.t > 0.1f && hit.t < 0.95f);
    CHECK(hit.point.x < -0.25f && hit.point.x > -3.0f);
    NavRaycastHit clearHit;
    CHECK(nav.Raycast({-5, 0, 6}, {5, 0, 6}, clearHit));
    CHECK(!clearHit.blocked);
    CHECK_NEAR(clearHit.t, 1.0f, 1e-4);

    NavMeshConfig badCfg;
    badCfg.cellSize = 0.0f;
    NavMesh bad;
    std::string badError;
    CHECK(!bad.Bake(verts, indices, badCfg, &badError));
    CHECK(!badError.empty());

    std::printf("NavMesh: path waypoints=%zu max|z|=%.2f avoidsWall=%d rayHit t=%.2f x=%.2f clearHit=%d\n",
                path.size(), MaxAbsZ(path), PathAvoidsWall(path) ? 1 : 0, hit.t, hit.point.x,
                clearHit.blocked ? 0 : 1);
}

void TestNpcAgent(NavMesh &nav)
{
    std::vector<Vec3> verts;
    std::vector<uint32_t> indices;
    BuildArena(verts, indices);

    PhysicsWorld::InitializeJolt();
    {
        PhysicsWorld physics;
        BodySettings floor;
        floor.position = {0.0f, -0.5f, 0.0f};
        CHECK(physics.AddBox({12.0f, 0.5f, 12.0f}, floor).IsValid());
        BodySettings wall;
        wall.position = {0.0f, 1.5f, 0.0f};
        CHECK(physics.AddBox({0.3f, 1.5f, 4.0f}, wall).IsValid());

        NpcAgentConfig cfg;
        cfg.patrolPoints = {{-5.0f, 0.0f, 2.0f}, {-5.0f, 0.0f, -2.0f}};
        cfg.visionRange = 15.0f;
        cfg.strafeRange = 4.5f;
        cfg.strafeDelay = 1.0f;
        NpcAgent agent;
        std::string error;
        CHECK(agent.Initialize(nav, cfg, &error));
        if (!error.empty())
            std::fprintf(stderr, "agent init error: %s\n", error.c_str());
        CHECK(agent.State() == NpcAgentState::Patrol);
        CHECK_NEAR(agent.Position().x, -5.0f, 1e-3);

        // Target behind the wall: LOS blocked, so Patrol does not become Chase.
        const Vec3 blockedTarget{5.0f, 0.0f, 0.0f};
        for (int i = 0; i < 5; ++i)
            agent.Update(1.0f / 60.0f, blockedTarget, true, physics);
        CHECK(agent.State() == NpcAgentState::Patrol);
        CHECK(!agent.HasLineOfSight());

        // Target moves to the same side with clear LOS: Patrol -> Chase.
        const Vec3 clearTarget{-4.0f, 0.0f, 0.0f};
        agent.Update(1.0f / 60.0f, clearTarget, true, physics);
        CHECK(agent.State() == NpcAgentState::Chase);
        CHECK(agent.HasLineOfSight());
        CHECK(!agent.CurrentPath().empty());

        // Target moves behind the wall again: Chase persists with LOS blocked and routes around the wall.
        agent.Update(1.0f / 60.0f, blockedTarget, true, physics);
        CHECK(agent.State() == NpcAgentState::Chase);
        CHECK(!agent.HasLineOfSight());
        CHECK(!agent.CurrentPath().empty());
        CHECK(PathAvoidsWall(agent.CurrentPath()));
        CHECK(MaxAbsZ(agent.CurrentPath()) > 4.0f);
        const Vec3 chasePos0 = agent.Position();
        const size_t blockedPathPoints = agent.CurrentPath().size();
        const float blockedPathMaxZ = MaxAbsZ(agent.CurrentPath());
        for (int i = 0; i < 20; ++i)
            agent.Update(1.0f / 60.0f, blockedTarget, true, physics);
        CHECK(agent.State() == NpcAgentState::Chase);
        const Vec3 chasePos1 = agent.Position();
        const float moved = std::sqrt((chasePos1.x - chasePos0.x) * (chasePos1.x - chasePos0.x) +
                                      (chasePos1.z - chasePos0.z) * (chasePos1.z - chasePos0.z));
        CHECK(moved > 0.1f);
        CHECK(PathAvoidsWall(agent.CurrentPath()));

        // Close target with clear LOS after the strafe delay enters Strafe.
        const Vec3 closeTarget{-3.5f, 0.0f, 1.5f};
        bool sawStrafe = false;
        for (int i = 0; i < 180; ++i) {
            agent.Update(1.0f / 60.0f, closeTarget, true, physics);
            if (agent.State() == NpcAgentState::Strafe) {
                sawStrafe = true;
                break;
            }
        }
        CHECK(sawStrafe);

        // Low health pushes Strafe/Chase into CoverRetreat.
        agent.SetHealth(0.2f);
        agent.Update(1.0f / 60.0f, closeTarget, true, physics);
        CHECK(agent.State() == NpcAgentState::CoverRetreat);

        std::printf("NpcAgent: patrol->chase(LOS)=ok blockedPath points=%zu max|z|=%.2f moved=%.2f "
                    "strafe=%d coverRetreat=%d\n",
                    blockedPathPoints, blockedPathMaxZ, moved, sawStrafe ? 1 : 0,
                    agent.State() == NpcAgentState::CoverRetreat ? 1 : 0);
    }
    PhysicsWorld::ShutdownJolt();
}

std::vector<uint8_t> MakeToneWav()
{
    const uint32_t sampleRate = 44100;
    const uint16_t channels = 2;
    const uint32_t frames = 480;
    const uint16_t bits = 16;
    const uint32_t dataSize = frames * channels * (bits / 8);
    std::vector<uint16_t> pcm(frames * channels);
    for (uint32_t i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(sampleRate);
        const int16_t sample = static_cast<int16_t>(std::sin(2.0f * 3.14159265f * 440.0f * t) * 16000.0f);
        pcm[i * 2] = static_cast<uint16_t>(sample);
        pcm[i * 2 + 1] = static_cast<uint16_t>(sample / 2);
    }
    std::vector<uint8_t> out;
    auto u16 = [&](uint16_t v) { out.push_back(uint8_t(v & 0xff)); out.push_back(uint8_t(v >> 8)); };
    auto u32 = [&](uint32_t v) {
        out.push_back(uint8_t(v & 0xff));
        out.push_back(uint8_t((v >> 8) & 0xff));
        out.push_back(uint8_t((v >> 16) & 0xff));
        out.push_back(uint8_t((v >> 24) & 0xff));
    };
    auto tag = [&](const char *s) { out.insert(out.end(), s, s + 4); };
    tag("RIFF");
    u32(36 + dataSize);
    tag("WAVE");
    tag("fmt ");
    u32(16);
    u16(1); // PCM
    u16(channels);
    u32(sampleRate);
    u32(sampleRate * channels * (bits / 8));
    u16(channels * (bits / 8));
    u16(bits);
    tag("data");
    u32(dataSize);
    for (uint16_t v : pcm) u16(v);
    return out;
}

void TestAudio()
{
    std::string error;
    const std::vector<uint8_t> wavBytes = MakeToneWav();
    PcmClip wavClip;
    CHECK(DecodeWav(wavBytes.data(), wavBytes.size(), wavClip, error));
    CHECK(error.empty());
    CHECK(wavClip.channels == 2);
    CHECK(wavClip.sampleRate == 44100);
    CHECK(wavClip.FrameCount() == 480);
    CHECK(wavClip.samples.size() == 960);
    CHECK_NEAR(wavClip.DurationSeconds(), 480.0f / 44100.0f, 1e-5);
    CHECK(wavClip.samples[0] == 0);
    CHECK(wavClip.samples[1] == 0);

    // Malformed / truncated WAVs fail cleanly.
    PcmClip badClip;
    error.clear();
    CHECK(!DecodeWav(nullptr, 0, badClip, error) && !error.empty());
    error.clear();
    CHECK(!DecodeWav(wavBytes.data(), 20, badClip, error) && !error.empty());
    {
        std::vector<uint8_t> truncated = wavBytes;
        truncated.resize(truncated.size() - 100);
        error.clear();
        CHECK(!DecodeWav(truncated.data(), truncated.size(), badClip, error));
        CHECK(!error.empty());
    }
    {
        const std::vector<uint8_t> unknown = {'N', 'O', 'P', 'E', 0, 0, 0, 0};
        error.clear();
        CHECK(!DecodeAudioMemory(unknown.data(), unknown.size(), badClip, error));
        CHECK(!error.empty());
    }
    error.clear();
    CHECK(!LoadAudioFile("Z:/openck_missing_audio_file.wav", badClip, error));
    CHECK(!error.empty());

    // Real Ogg Vorbis decode through stb_vorbis.
    const std::vector<uint8_t> oggBytes = HexToBytes(kOggToneHex);
    CHECK(oggBytes.size() == 2772);
    PcmClip oggClip;
    error.clear();
    const bool oggOk = DecodeOgg(oggBytes.data(), oggBytes.size(), oggClip, error);
    CHECK(oggOk);
    if (!oggOk) {
        std::fprintf(stderr, "ogg decode error: %s\n", error.c_str());
    } else {
        CHECK(oggClip.channels == 1);
        CHECK(oggClip.sampleRate == 8000);
        CHECK(oggClip.FrameCount() > 500);
        CHECK(oggClip.FrameCount() < 3000);
        int maxAbs = 0;
        for (int16_t s : oggClip.samples)
            maxAbs = std::max(maxAbs, std::abs(int(s)));
        CHECK(maxAbs > 500);
        std::printf("OGG: channels=%d rate=%d frames=%zu duration=%.3fs maxAbs=%d\n", oggClip.channels,
                    oggClip.sampleRate, oggClip.FrameCount(), oggClip.DurationSeconds(), maxAbs);
    }
    error.clear();
    const uint8_t badOgg[16] = {'O', 'g', 'g', 'S', 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    CHECK(!DecodeOgg(badOgg, sizeof(badOgg), badClip, error));
    CHECK(!error.empty());

    // Forced headless mode (no audio device): decoders and handles work, playback fails gracefully.
    {
#ifdef _WIN32
        _putenv_s("OPENCK_AUDIO_DISABLE", "1");
#else
        setenv("OPENCK_AUDIO_DISABLE", "1", 1);
#endif
        AudioEngine headless;
        std::string headlessStatus;
        CHECK(headless.Initialize(&headlessStatus));
        CHECK(headless.IsInitialized());
        CHECK(!headless.HasDevice());
        std::string headlessError;
        const AudioEngine::SoundHandle headlessSound = headless.LoadSoundFromMemory(wavBytes, &headlessError);
        CHECK(headlessSound != 0);
        CHECK(headlessError.empty());
        CHECK(headless.GetClip(headlessSound) != nullptr);
        const AudioEngine::VoiceHandle headlessVoice = headless.Play(headlessSound, {0, 0, 0}, 0.5f, false);
        CHECK(headlessVoice == 0);
        CHECK(!headless.LastError().empty());
        headless.SetVoiceVolume(1, 0.5f);
        headless.SetMasterVolume(0.25f);
        headless.Stop(1);
        const bool headlessHadDevice = headless.HasDevice();
        headless.Shutdown();
#ifdef _WIN32
        _putenv_s("OPENCK_AUDIO_DISABLE", "");
#else
        unsetenv("OPENCK_AUDIO_DISABLE");
#endif
        std::printf("Audio headless: device=%d sound=%u voice=%u status='%s'\n", headlessHadDevice ? 1 : 0,
                    static_cast<unsigned>(headlessSound), static_cast<unsigned>(headlessVoice),
                    headlessStatus.c_str());
    }

    AudioEngine audio;
    std::string status;
    CHECK(audio.Initialize(&status));
    CHECK(audio.IsInitialized());
    audio.SetListenerPosition({1.0f, 2.0f, 3.0f});
    audio.SetListenerOrientation({0.0f, 0.0f, -1.0f}, {0.0f, 1.0f, 0.0f});

    error.clear();
    const AudioEngine::SoundHandle wavHandle = audio.LoadSoundFromMemory(wavBytes, &error);
    CHECK(wavHandle != 0);
    CHECK(error.empty());
    const PcmClip *registered = audio.GetClip(wavHandle);
    CHECK(registered != nullptr);
    if (registered != nullptr) {
        CHECK(registered->FrameCount() == 480);
        CHECK(registered->channels == 2);
    }

    const AudioEngine::SoundHandle oggHandle = audio.LoadSoundFromMemory(oggBytes, &error);
    CHECK(oggHandle != 0);

    // Missing/malformed assets are rejected cleanly by the engine too.
    error.clear();
    CHECK(audio.LoadSoundFile("Z:/openck_missing_audio_file.wav", &error) == 0);
    CHECK(!error.empty());
    {
        const std::vector<uint8_t> junk = {'J', 'U', 'N', 'K', 1, 2, 3, 4};
        error.clear();
        CHECK(audio.LoadSoundFromMemory(junk, &error) == 0);
        CHECK(!error.empty());
    }

    audio.SetMasterVolume(0.5f);
    CHECK_NEAR(audio.MasterVolume(), 0.5f, 1e-6);
    const AudioEngine::VoiceHandle voice = audio.Play(wavHandle, {2.0f, 1.0f, 0.0f}, 0.8f, false);
    if (audio.HasDevice() && voice != 0) {
        audio.SetVoiceVolume(voice, 0.25f);
        audio.SetMasterVolume(0.8f);
        audio.Stop(voice);
        audio.Stop(voice);
    } else if (audio.HasDevice()) {
        // Context opened but the host OpenAL driver refused playback; engine stays graceful.
        CHECK(!audio.LastError().empty());
    } else {
        CHECK(voice == 0);
        CHECK(!audio.LastError().empty());
    }
    const bool hadDevice = audio.HasDevice();
    const std::string lastError = audio.LastError();
    audio.SetVoiceVolume(0, 0.5f);
    audio.Stop(9999);
    audio.Shutdown();
    CHECK(!audio.IsInitialized());

    std::printf("Audio: device=%d backend='%s' wavFrames=%zu oggFrames=%zu voice=%u error='%s'\n",
                hadDevice ? 1 : 0, status.c_str(), wavClip.FrameCount(), oggClip.FrameCount(),
                static_cast<unsigned>(voice), lastError.c_str());
}

} // namespace

int main()
{
    TestNavMesh();

    std::vector<Vec3> verts;
    std::vector<uint32_t> indices;
    BuildArena(verts, indices);
    NavMesh agentNav;
    NavMeshConfig cfg;
    std::string error;
    if (agentNav.Bake(verts, indices, cfg, &error))
        TestNpcAgent(agentNav);
    else {
        ++g_failures;
        std::fprintf(stderr, "FAIL: agent navmesh bake failed: %s\n", error.c_str());
    }

    TestAudio();

    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
