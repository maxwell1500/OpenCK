// Standalone M6 test (no QtTest): real Lua 5.4 host, GameSession combat/reload/doors,
// NPC AI updates and atomic JSON save/load.
#include "game/GameSession.hpp"
#include "script/LuaHost.hpp"
#include "PhysicsWorld.hpp"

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

const std::string kGameJson = "C:/Users/max/Projects/SunforgeTestGame/game.json";

bool FileExists(const std::string &path)
{
    std::error_code ec;
    return std::filesystem::is_regular_file(std::filesystem::u8path(path), ec);
}

bool WriteTextFile(const std::filesystem::path &path, const std::string &text)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(out);
}

bool Contains(const std::vector<std::string> &values, const std::string &needle)
{
    for (const std::string &value : values) {
        if (value.find(needle) != std::string::npos)
            return true;
    }
    return false;
}

const NpcSnapshot *FindNpc(const GameSession &session, const std::string &refEditorId)
{
    for (const NpcSnapshot &npc : session.Npcs()) {
        if (npc.refEditorId == refEditorId)
            return &npc;
    }
    return nullptr;
}

const GameInstance *FindInstance(const GameSession &session, const std::string &refEditorId)
{
    for (const GameInstance &inst : session.World().cell.instances) {
        if (inst.refEditorId == refEditorId)
            return &inst;
    }
    return nullptr;
}

std::string MakeVariantManifest(const std::filesystem::path &dir, const std::string &genre)
{
    const std::filesystem::path path = dir / (genre + "_game.json");
    const std::string text =
        "{\n"
        "    \"title\": \"Chronicles of the Sunforge\",\n"
        "    \"genre\": \"" +
        genre +
        "\",\n"
        "    \"plugin\": \"chronicles_of_the_sunforge.esm\",\n"
        "    \"dataDir\": \"C:/Users/max/Projects/SunforgeTestGame/Data\",\n"
        "    \"startCell\": \"Starter_SunforgeKeep\",\n"
        "    \"windowWidth\": 1280,\n"
        "    \"windowHeight\": 720\n"
        "}\n";
    if (!WriteTextFile(path, text)) {
        std::fprintf(stderr, "cannot write manifest variant '%s'\n", path.u8string().c_str());
        return std::string();
    }
    return path.u8string();
}

void TestLua()
{
    GameSession session;
    std::string error;
    CHECK(session.Initialize(kGameJson, &error));
    if (!error.empty())
        std::fprintf(stderr, "session init error: %s\n", error.c_str());
    CHECK(session.Genre() == GenreMode::Rpg);
    CHECK(session.Npcs().size() == 2);

    LuaHost lua;
    CHECK(lua.Initialize(&session, &error));
    CHECK(lua.IsInitialized());
    CHECK(std::strstr(LuaHost::LuaVersion(), "Lua 5.4") != nullptr);

    const char *script = R"(
        log("lua-host-ready")
        show_message("hello from lua")
        local q = set_quest_stage("Starter_MQ01", 2)
        local a = add_item("Starter_SunsteelBlade", 1)
        local b = add_item("Starter_VitalityDraught", 2)
        local hp = mod_health(-15)
        local stage = get_quest_stage("Starter_MQ01")
        if not q or not a or not b then error("host function failed") end
        if stage ~= 2 then error("quest stage mismatch") end
        if hp ~= 85 then error("health mismatch: " .. tostring(hp)) end
        if os ~= nil or io ~= nil or debug ~= nil or package ~= nil or require ~= nil
           or load ~= nil or dofile ~= nil or loadfile ~= nil then
            error("sandbox escape")
        end
    )";
    error.clear();
    CHECK(lua.Execute(script, &error));
    if (!error.empty())
        std::fprintf(stderr, "lua script error: %s\n", error.c_str());
    CHECK(session.GetQuestStage("Starter_MQ01") == 2);
    CHECK(session.ItemCount("Starter_SunsteelBlade") == 1);
    CHECK(session.ItemCount("Starter_VitalityDraught") == 2);
    CHECK_NEAR(session.Stats().health, 85.0f, 1e-4);
    CHECK(lua.Logs().size() == 1 && lua.Logs().front() == "lua-host-ready");
    CHECK(lua.Messages().size() == 1 && lua.Messages().front() == "hello from lua");
    CHECK(Contains(session.Notifications(), "hello from lua"));

    // Infinite loop must abort via the instruction-count hook instead of hanging.
    lua.SetInstructionLimit(20000);
    error.clear();
    const bool loopOk = lua.Execute("while true do end", &error);
    const uint64_t abortedAt = lua.InstructionCount();
    CHECK(!loopOk);
    CHECK(error.find("instruction limit") != std::string::npos);
    CHECK(abortedAt >= 20000);

    // The VM stays usable after the watchdog error.
    lua.SetInstructionLimit(1000000);
    error.clear();
    CHECK(lua.Execute("add_item('Starter_SilverBolt', 3); show_message('after-watchdog')", &error));
    CHECK(session.ItemCount("Starter_SilverBolt") == 3);
    CHECK(Contains(session.Notifications(), "after-watchdog"));

    error.clear();
    CHECK(!lua.Execute("this is not valid lua", &error));
    CHECK(!error.empty());

    std::printf("Lua: version='%s' hostFunctions=ok watchdogAbortedAt=%llu sandbox=ok syntaxError=rejected\n",
                LuaHost::LuaVersion(), static_cast<unsigned long long>(abortedAt));
    lua.Shutdown();
    CHECK(!lua.IsInitialized());
}

void TestShooterCombatAndReload(const std::filesystem::path &tempDir)
{
    const std::string shooterJson = MakeVariantManifest(tempDir, "shooter");
    CHECK(!shooterJson.empty());
    GameSession session;
    std::string error;
    CHECK(session.Initialize(shooterJson, &error));
    if (!error.empty())
        std::fprintf(stderr, "shooter session init error: %s\n", error.c_str());
    CHECK(session.Genre() == GenreMode::Shooter);
    CHECK(session.CellEditorId() == "Starter_SunforgeKeep");
    CHECK(session.Npcs().size() == 2);

    const NpcSnapshot *before = FindNpc(session, "Starter_MentorNpcRef");
    CHECK(before != nullptr);
    if (before != nullptr) {
        CHECK(before->alive);
        CHECK_NEAR(before->health, 100.0f, 1e-4);
        CHECK(before->state == NpcAgentState::Patrol);
        const Vec3 startPos = before->position;
        session.SetPlayerPosition({0.0f, 0.0f, 0.0f});
        session.SetPlayerAim(0.0f, 0.0f);
        for (int tick = 0; tick < 10; ++tick)
            session.Update(1.0f / 60.0f);
        const NpcSnapshot *afterUpdate = FindNpc(session, "Starter_MentorNpcRef");
        CHECK(afterUpdate != nullptr);
        if (afterUpdate != nullptr) {
            CHECK(afterUpdate->state == NpcAgentState::Chase);
            const float moved = std::sqrt((afterUpdate->position.x - startPos.x) *
                                              (afterUpdate->position.x - startPos.x) +
                                          (afterUpdate->position.z - startPos.z) *
                                              (afterUpdate->position.z - startPos.z));
            CHECK(moved > 0.1f);
        }
    }

    // The Jolt ray from the player eye hits the NPC's physics body.
    const GameInstance *npcInst = FindInstance(session, "Starter_MentorNpcRef");
    CHECK(npcInst != nullptr);
    if (npcInst != nullptr) {
        CHECK(npcInst->body.IsValid());
        const RayHit rayHit = session.World().physics.CastRay({0.0f, 1.5f, 0.0f}, {0.0f, 0.0f, -10.0f});
        CHECK(rayHit.hit);
        CHECK(rayHit.body.value == npcInst->body.value);
    }

    session.SetPlayerPosition({0.0f, 0.0f, 0.0f});
    session.SetPlayerAim(0.0f, 0.0f);
    CHECK(session.MagazineAmmo() == session.MagazineSize());
    CHECK(session.FireWeapon());
    CHECK(session.MagazineAmmo() == session.MagazineSize() - 1);
    CHECK(session.RecoilOffset() > 0.0f);
    CHECK(session.HitMarkerTimer() > 0.0f);
    const NpcSnapshot *hit1 = FindNpc(session, "Starter_MentorNpcRef");
    CHECK(hit1 != nullptr && hit1->alive);
    CHECK_NEAR(hit1 != nullptr ? hit1->health : 0.0f, 50.0f, 1e-3);
    const float healthAfterOneShot = hit1 != nullptr ? hit1->health : 0.0f;

    CHECK(session.FireWeapon());
    const NpcSnapshot *dead = FindNpc(session, "Starter_MentorNpcRef");
    CHECK(dead != nullptr && !dead->alive);
    CHECK_NEAR(dead != nullptr ? dead->health : -1.0f, 0.0f, 1e-4);
    CHECK(session.IsNpcDefeated("Starter_MentorNpcRef"));
    CHECK(session.Stats().level == 2);
    CHECK(session.Stats().xp == 20);
    CHECK(session.MagazineAmmo() == session.MagazineSize() - 2);
    CHECK(session.HitMarkerTimer() > 0.0f);
    if (npcInst != nullptr)
        CHECK(!npcInst->body.IsValid());

    // R reload cycle: blocked firing during reload, timer completion refills the magazine.
    CHECK(session.Reload());
    CHECK(session.IsReloading());
    CHECK(session.ReloadTimer() > 1.0f);
    CHECK(!session.FireWeapon());
    session.Update(0.5f);
    CHECK(session.IsReloading());
    CHECK(session.MagazineAmmo() == session.MagazineSize() - 2);
    session.Update(0.8f);
    CHECK(!session.IsReloading());
    CHECK(session.MagazineAmmo() == session.MagazineSize());
    CHECK_NEAR(session.ReloadTimer(), 0.0f, 1e-6);
    CHECK(!session.Reload());

    std::printf("Shooter: genre=%s npcChase=ok castRayNpc=ok hp=%.0f->%.0f kill=1 xp=%d level=%d ammo=%d reload=ok\n",
                GenreModeName(session.Genre()), healthAfterOneShot, 0.0f, session.Stats().xp, session.Stats().level,
                session.MagazineAmmo());
}

void TestRpgMelee()
{
    GameSession session;
    std::string error;
    CHECK(session.Initialize(kGameJson, &error));
    CHECK(session.Genre() == GenreMode::Rpg);
    CHECK(ParseGenreMode("hybrid") == GenreMode::Hybrid);
    CHECK(session.Npcs().size() == 2);

    session.SetPlayerPosition({0.0f, 0.0f, 0.0f});
    session.SetPlayerAim(0.0f, 0.0f);
    CHECK(session.MeleeAttack());
    const NpcSnapshot *hit = FindNpc(session, "Starter_MentorNpcRef");
    CHECK(hit != nullptr && hit->alive);
    CHECK_NEAR(hit != nullptr ? hit->health : 0.0f, 50.0f, 1e-3);
    CHECK(!session.MeleeAttack()); // cooldown gate
    session.Update(0.5f);
    CHECK(session.MeleeCooldown() <= 0.0f);
    CHECK(session.MeleeAttack());
    const NpcSnapshot *dead = FindNpc(session, "Starter_MentorNpcRef");
    CHECK(dead != nullptr && !dead->alive);
    CHECK(session.IsNpcDefeated("Starter_MentorNpcRef"));
    CHECK(session.Stats().level == 2);
    CHECK(session.Stats().xp == 20);
    CHECK(session.Stats().maxHealth > 100.0f);

    std::printf("RPG: meleeKill=1 xp=%d level=%d maxHealth=%.0f\n", session.Stats().xp, session.Stats().level,
                session.Stats().maxHealth);
}

void TestInteractionsAndDoors()
{
    GameSession session;
    std::string error;
    CHECK(session.Initialize(kGameJson, &error));
    CHECK(session.CellEditorId() == "Starter_SunforgeKeep");
    const uint64_t rev0 = session.WorldRevision();

    // Pick up the weapon at (1.4, 0.2, -1.2).
    session.SetPlayerPosition({1.4f, 0.0f, -1.6f});
    CHECK(session.Interact());
    CHECK(session.ItemCount("Starter_SunsteelBlade") == 1);
    CHECK(session.Equipped("WEAP") == "Starter_SunsteelBlade");
    CHECK(session.IsPickupCollected("Starter_HubWeaponPickupRef"));
    const GameInstance *weaponInst = FindInstance(session, "Starter_HubWeaponPickupRef");
    CHECK(weaponInst != nullptr && weaponInst->collected);

    // Open the armory chest at (2.4, 0, -2.0).
    session.SetPlayerPosition({2.4f, 0.0f, -2.6f});
    CHECK(session.Interact());
    CHECK(session.IsContainerOpened("Starter_HubChestRef"));
    CHECK(session.ItemCount("Starter_SunwardCuirass") == 1);
    CHECK(session.CategoryCount("ARMO") == 1);
    CHECK(session.ItemCount("Starter_VitalityDraught") == 2);
    CHECK(session.Interact()); // empty chest, no duplicate loot
    CHECK(session.ItemCount("Starter_SunwardCuirass") == 1);

    // Talk to the nearby NPC, then close the dialogue with E/Interact.
    session.SetPlayerPosition({0.0f, 0.0f, -1.5f});
    CHECK(session.Interact());
    CHECK(session.Dialogue().active);
    CHECK(session.Dialogue().npcRefEditorId == "Starter_MentorNpcRef");
    CHECK(!session.Dialogue().npcName.empty());
    const std::string npcName = session.Dialogue().npcName;
    CHECK(session.Interact());
    CHECK(!session.Dialogue().active);

    // XTEL door teleport hub -> dungeon -> hub.
    session.SetPlayerPosition({0.0f, 0.0f, -5.0f});
    CHECK(session.Interact());
    CHECK(session.CellEditorId() == "Starter_SunforgeKeep"); // door swings before loading
    session.Update(0.5f);
    CHECK(session.CellEditorId() == "Starter_IronvaultCatacomb");
    CHECK(session.World().cell.name == "Ironvault Catacomb");
    CHECK(session.WorldRevision() > rev0);
    Vec3 pos = session.PlayerPosition();
    CHECK_NEAR(pos.x, 0.0f, 0.05f);
    CHECK_NEAR(pos.z, 4.5f, 0.05f);
    CHECK_NEAR(session.PlayerYaw(), 0.0f, 1e-4);
    CHECK(session.Npcs().size() == 1);
    CHECK(FindNpc(session, "Starter_DungeonBossRef") != nullptr);
    const uint64_t rev1 = session.WorldRevision();

    // The player lands next to the dungeon return door at (0, 0, 5.6).
    CHECK(session.Interact());
    CHECK(session.CellEditorId() == "Starter_IronvaultCatacomb");
    session.Update(0.5f);
    CHECK(session.CellEditorId() == "Starter_SunforgeKeep");
    CHECK(session.WorldRevision() > rev1);
    pos = session.PlayerPosition();
    CHECK_NEAR(pos.x, 0.0f, 0.05f);
    CHECK_NEAR(pos.z, -4.5f, 0.05f);
    CHECK_NEAR(session.PlayerYaw(), 3.1415927f, 1e-3);
    CHECK(session.Npcs().size() == 2);
    CHECK(session.IsPickupCollected("Starter_HubWeaponPickupRef"));
    CHECK(session.IsContainerOpened("Starter_HubChestRef"));

    std::printf("Interact: pickup=Starter_SunsteelBlade chest=Starter_SunwardCuirass dialogue='%s' "
                "doors=Starter_SunforgeKeep<->Starter_IronvaultCatacomb\n",
                npcName.c_str());
}

void TestSaveLoad(const std::filesystem::path &tempDir)
{
    GameSession session;
    std::string error;
    CHECK(session.Initialize(kGameJson, &error));

    // Defeat an NPC, change stats/inventory/quests, move the player.
    session.SetPlayerPosition({0.0f, 0.0f, 0.0f});
    session.SetPlayerAim(0.0f, 0.0f);
    CHECK(session.MeleeAttack());
    session.Update(0.5f);
    CHECK(session.MeleeAttack());
    CHECK(session.IsNpcDefeated("Starter_MentorNpcRef"));
    CHECK(session.Stats().level == 2);
    CHECK(session.ModifyHealth(-25.0f));
    CHECK(session.AddItem("Starter_SunsteelBlade", 1, "WEAP"));
    CHECK(session.AddItem("Starter_VitalityDraught", 2, "ALCH"));
    CHECK(session.Equip("Starter_SunsteelBlade"));
    session.SetQuestStage("Starter_MQ01", 3);
    session.SetPlayerPosition({1.25f, 0.0f, -0.75f});
    session.SetPlayerAim(0.6f, -0.12f);
    const float savedHealth = session.Stats().health;
    CHECK_NEAR(savedHealth, 85.0f, 1e-4);

    const std::filesystem::path savePath = tempDir / "save.json";
    const std::string savePathUtf8 = savePath.u8string();
    error.clear();
    CHECK(session.Save(savePathUtf8, &error));
    CHECK(error.empty());
    CHECK(std::filesystem::is_regular_file(savePath));
    CHECK(!std::filesystem::exists(std::filesystem::path(savePathUtf8 + ".tmp")));
    CHECK(std::filesystem::file_size(savePath) > 100);

    // Mutate and switch cells, then load the save back.
    session.SetPlayerPosition({-2.0f, 0.0f, 2.0f});
    session.SetPlayerAim(0.0f, 0.0f);
    session.AddItem("Starter_AetherElixir", 1, "ALCH");
    session.SetQuestStage("Starter_MQ01", 9);
    CHECK(session.TeleportThroughDoor("Starter_HubToDungeonDoorRef", &error));
    CHECK(session.CellEditorId() == "Starter_IronvaultCatacomb");

    error.clear();
    CHECK(session.Load(savePathUtf8, &error));
    CHECK(error.empty());
    CHECK(session.CellEditorId() == "Starter_SunforgeKeep");
    const Vec3 pos = session.PlayerPosition();
    CHECK_NEAR(pos.x, 1.25f, 1e-3);
    CHECK_NEAR(pos.y, 0.0f, 1e-3);
    CHECK_NEAR(pos.z, -0.75f, 1e-3);
    CHECK_NEAR(session.PlayerYaw(), 0.6f, 1e-4);
    CHECK_NEAR(session.PlayerPitch(), -0.12f, 1e-4);
    CHECK_NEAR(session.Stats().health, savedHealth, 1e-3);
    CHECK(session.Stats().level == 2);
    CHECK(session.Stats().xp == 20);
    CHECK(session.ItemCount("Starter_SunsteelBlade") == 1);
    CHECK(session.ItemCount("Starter_VitalityDraught") == 2);
    CHECK(session.ItemCount("Starter_AetherElixir") == 0);
    CHECK(session.Equipped("WEAP") == "Starter_SunsteelBlade");
    CHECK(session.GetQuestStage("Starter_MQ01") == 3);
    CHECK(session.IsNpcDefeated("Starter_MentorNpcRef"));
    const NpcSnapshot *dead = FindNpc(session, "Starter_MentorNpcRef");
    CHECK(dead != nullptr && !dead->alive);
    CHECK(Contains(session.Notifications(), "Loaded save"));

    // Atomic overwrite of an existing save, then verify the new value wins.
    session.SetQuestStage("Starter_MQ01", 4);
    error.clear();
    CHECK(session.Save(savePathUtf8, &error));
    CHECK(error.empty());
    CHECK(!std::filesystem::exists(std::filesystem::path(savePathUtf8 + ".tmp")));
    session.SetQuestStage("Starter_MQ01", 5);
    CHECK(session.Load(savePathUtf8, &error));
    CHECK(session.GetQuestStage("Starter_MQ01") == 4);

    // Malformed save is rejected without mutating live session state.
    const std::filesystem::path badPath = tempDir / "bad_save.json";
    CHECK(WriteTextFile(badPath, "{\"cell\": \"Starter_SunforgeKeep\", \"player\": {"));
    error.clear();
    CHECK(!session.Load(badPath.u8string(), &error));
    CHECK(!error.empty());
    CHECK(session.CellEditorId() == "Starter_SunforgeKeep");
    CHECK(session.GetQuestStage("Starter_MQ01") == 4);
    CHECK(session.ItemCount("Starter_SunsteelBlade") == 1);

    std::printf("Save: cell=%s pos=(%.2f, %.2f, %.2f) items=%d quest=%d deadNpc=%d overwrite=ok "
                "malformed=rejected\n",
                session.CellEditorId().c_str(), pos.x, pos.y, pos.z, session.ItemCount("Starter_SunsteelBlade"),
                session.GetQuestStage("Starter_MQ01"), dead != nullptr && !dead->alive ? 1 : 0);
}

} // namespace

int main()
{
    if (!FileExists(kGameJson)) {
        std::printf("SunforgeTestGame absent at %s; skipping M6 gameplay checks\n", kGameJson.c_str());
        return 0;
    }
    const std::filesystem::path tempDir = std::filesystem::temp_directory_path() / "openck_m6_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PhysicsWorld::InitializeJolt();
    TestLua();
    TestShooterCombatAndReload(tempDir);
    TestRpgMelee();
    TestInteractionsAndDoors();
    TestSaveLoad(tempDir);
    PhysicsWorld::ShutdownJolt();

    std::filesystem::remove_all(tempDir, ec);
    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
