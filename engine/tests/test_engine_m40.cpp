// OpenCK v3.0 M40 tests: live dying Skyrim SE 99-bone humanoid ragdoll verification
// and 10x repeated PIE load/unload soak test (zero leaked Jolt bodies, bounded memory).
#include "game/GameSession.hpp"
#include "physics/PhysicsWorld.hpp"
#include "physics/Ragdoll.hpp"
#include "render/GameWorld.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#endif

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

double WorkingSetMb()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
#endif
    return 0.0;
}

bool FiniteVec3(const openck::Vec3 &v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

void TestLiveSkyrimDyingRagdoll()
{
    const std::filesystem::path skyrimEsm =
        "C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content/Data/Skyrim.esm";
    if (!std::filesystem::is_regular_file(skyrimEsm)) {
        std::printf("M40 live SSE dying ragdoll: skipped (Skyrim.esm not installed)\n");
        return;
    }

    int leaked = 0;
    {
        openck::GameSession session;
        std::string err;
        CHECK(session.Initialize(skyrimEsm.u8string(), &err, "Riverwood"));
        CHECK(!session.World().characterInstances.empty());

        // Find a real assembled humanoid NPC in Riverwood (with skyrim character skeleton).
        int targetCharIdx = -1;
        std::string targetRef;
        for (size_t i = 0; i < session.World().characterInstances.size(); ++i) {
            const auto &ci = session.World().characterInstances[i];
            if (ci.modelIndex >= session.World().characterModels.size())
                continue;
            const auto &cm = session.World().characterModels[ci.modelIndex];
            const bool isHumanoid = cm.skeletonKind.find("actors/character/") != std::string::npos;
            if (isHumanoid && !ci.refEditorId.empty()) {
                for (const auto &npc : session.Npcs()) {
                    if (npc.refEditorId == ci.refEditorId && npc.alive) {
                        targetCharIdx = static_cast<int>(i);
                        targetRef = ci.refEditorId;
                        break;
                    }
                }
                if (targetCharIdx >= 0)
                    break;
            }
        }
        CHECK(targetCharIdx >= 0);
        if (targetCharIdx < 0)
            return;

        for (int i = 0; i < 5; ++i)
            session.Update(1.0f / 60.0f);

        // Attack the real SSE NPC via the real MeleeAttack gameplay path (2 swings @ 50 dmg).
        bool died = false;
        for (int swing = 0; swing < 5 && !died; ++swing) {
            openck::Vec3 pos{};
            bool stillAlive = false;
            for (const auto &npc : session.Npcs()) {
                if (npc.refEditorId == targetRef) {
                    pos = npc.position;
                    stillAlive = npc.alive;
                    break;
                }
            }
            if (!stillAlive) {
                died = true;
                break;
            }
            session.SetPlayerPosition({pos.x, pos.y, pos.z + 1.3f});
            session.SetPlayerAim(0.0f, 0.0f);
            session.MeleeAttack();
            for (const auto &npc : session.Npcs()) {
                if (npc.refEditorId == targetRef && !npc.alive) {
                    died = true;
                    break;
                }
            }
            if (!died)
                session.Update(0.5f);
        }
        if (!died) {
            for (const auto &npc : session.Npcs()) {
                if (npc.refEditorId == targetRef)
                    died = !npc.alive;
            }
        }
        CHECK(died);

        const auto &ci = session.World().characterInstances[static_cast<size_t>(targetCharIdx)];
        const bool hasRagdoll = (ci.ragdoll != nullptr && ci.ragdoll->IsValid());
        CHECK(hasRagdoll);
        if (!hasRagdoll) {
            std::printf("M40 live SSE dying ragdoll: npc='%s' ragdoll=MISSING\n", targetRef.c_str());
            return;
        }

        const openck::BodyId headBody = ci.ragdoll->BodyForBone("head");
        const openck::BodyId spineBody = ci.ragdoll->BodyForBone("spine");
        CHECK(headBody.IsValid());
        CHECK(spineBody.IsValid());
        if (!headBody.IsValid() || !spineBody.IsValid())
            return;

        const openck::Vec3 headStart = session.World().physics.GetPosition(headBody);
        const openck::Vec3 spineStart = session.World().physics.GetPosition(spineBody);

        // Step Jolt physics + session for 1.5s and confirm collapse + no NaN/explosion.
        for (int i = 0; i < 90; ++i) {
            session.World().physics.StepFixed();
            session.Update(1.0f / 60.0f);
        }

        const openck::Vec3 headEnd = session.World().physics.GetPosition(headBody);
        const openck::Vec3 spineEnd = session.World().physics.GetPosition(spineBody);
        const bool finiteOk = FiniteVec3(headEnd) && FiniteVec3(spineEnd);
        CHECK(finiteOk);
        CHECK(headEnd.y < headStart.y - 0.1f);
        std::printf("M40 live SSE dying ragdoll: npc='%s' skel='%s' parts=%zu joints=%zu headY %.3f->%.3f spineDz=%.3f finite=%d\n",
                    targetRef.c_str(),
                    session.World().characterModels[ci.modelIndex].skeletonKind.c_str(),
                    ci.ragdoll->Parts().size(), ci.ragdoll->JointCount(),
                    headStart.y, headEnd.y, spineEnd.z - spineStart.z, finiteOk ? 1 : 0);
        leaked = static_cast<int>(session.World().physics.LeakedBodyCount());
    }
    CHECK(leaked == 0);
    std::printf("M40 live SSE dying ragdoll cleanup: leaked_bodies=%d\n", leaked);
}

void TestPieSoakSunforge()
{
    const std::filesystem::path gameJson = "C:/Users/max/Projects/SunforgeTestGame/game.json";
    if (!std::filesystem::is_regular_file(gameJson)) {
        std::printf("M40 PIE 10x soak: skipped (SunforgeTestGame not found)\n");
        return;
    }

    double firstMb = 0.0;
    double lastMb = 0.0;
    double peakMb = 0.0;
    for (int iter = 0; iter < 10; ++iter) {
        openck::GameSession session;
        std::string err;
        CHECK(session.Initialize(gameJson.u8string(), &err));
        for (int f = 0; f < 10; ++f)
            session.Update(1.0f / 60.0f);
        const size_t leaked = session.World().physics.LeakedBodyCount();
        CHECK(leaked == 0);
        const double mb = WorkingSetMb();
        if (iter == 0)
            firstMb = mb;
        lastMb = mb;
        if (mb > peakMb)
            peakMb = mb;
    }
    CHECK(peakMb < firstMb + 128.0);
    std::printf("M40 PIE 10x soak: iterations=10 first_mb=%.1f last_mb=%.1f peak_mb=%.1f leaked=0\n",
                firstMb, lastMb, peakMb);
}

void TestCompassAndClockHelpers()
{
    constexpr float kPi = 3.14159265358979323846f;
    CHECK(std::string(openck::CompassDirectionName(0.0f)) == "N");
    CHECK(std::string(openck::CompassDirectionName(kPi * 0.25f)) == "NE");
    CHECK(std::string(openck::CompassDirectionName(kPi * 0.5f)) == "E");
    CHECK(std::string(openck::CompassDirectionName(kPi)) == "S");
    CHECK(std::string(openck::CompassDirectionName(-kPi * 0.5f)) == "W");
    CHECK(std::string(openck::CompassDirectionName(kPi * 1.75f)) == "NW");
    CHECK(openck::FormatGameClock(8.5f) == "08:30");
    CHECK(openck::FormatGameClock(24.0f) == "00:00");
    CHECK(openck::FormatGameClock(14.25f) == "14:15");
    std::printf("M43 HUD helpers: compass 8-way + clock formatting ok\n");
}

} // namespace

int main()
{
    openck::PhysicsWorld::InitializeJolt();
    TestCompassAndClockHelpers();
    TestLiveSkyrimDyingRagdoll();
    TestPieSoakSunforge();
    openck::PhysicsWorld::ShutdownJolt();

    if (gFailures != 0) {
        std::fprintf(stderr, "FAIL: %d/%d checks failed\n", gFailures, gChecks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", gChecks);
    return 0;
}
