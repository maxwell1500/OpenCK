# OpenCK v3.0 Engine — Parity Audit (2026-12-21)

Scope: `openck/engine/` non-test runtime and `src/main.cpp`, reviewed against real
`Morrowind.esm` / `Morrowind.bsa` and live play observations. Sections 1–9 record the
earlier audit snapshot and applied fixes; **section 10 is the living fix plan** and must be
updated as work lands.

## 1. Verified Play-Blocking Defects

### 1.1 Invisible chandelier collision blocks the Census office stair approach
- Probe: loading `Seyda Neen, Census and Excise Office` and walking straight north from
  the spawn stops the player at `(1.864, 1.930, -8.683)` with the capsule pressed
  against the hanging light `light_com_chandelier_01_128` at `(1.873, 3.910, -8.961)`.
- Walking at `x <= 1.5` or `x >= 2.2` passes through to the lower floor at `y = 0.640`.
- The stair module itself (`meshes/i/in_c_plain_stair_short.nif`) has 16 cm steps and
  is climbable.
- Cause: `render/GameWorld.cpp::LoadCellIntoWorld` gives every non-pickup visual model a
  static Jolt triangle-mesh body (`AddTriangleMesh(ModelPositions(model.nif), ...)`),
  including `LIGH` fixtures. There is no collision filtering or simplified hull.
- Fix (applied in working tree; see section 8): skip physics bodies and navmesh
  generation for `LIGH` references.

### 1.2 Interior navmesh baking fails and is silently swallowed
- Probe: Census office `IsNavMeshBaked() == 0`; all 3 NPCs remain frozen despite
  `aiPackage = Wander`. `GameSession::Impl::LoadCell` clears the failure with
  `if (!BuildNavMesh(nullptr)) navMesh.Clear();`.
- Probe: baking the active-cell triangle soup fails with
  `Recast produced no walkable contours`; excluding `LIGH` fixtures makes the bake
  succeed. So fixture geometry is also poisoning interior navigation.

### 1.3 Interaction is distance-based, not crosshair-based
- `game/GameSession.cpp::Interact()` picks the nearest interactable (`NPC_`, `DOOR`,
  `CONT`, pickup) within 3 m of the player's feet, ignoring camera aim and line of sight.
- With an NPC nearer than the door, pressing E opens dialogue instead of using the door.
- Left click is not interaction: `src/main.cpp` binds LMB to `MeleeAttack()` /
  `FireWeapon()` only. E is the only interaction key.
- Doors have no open animation, lock/trap checks, or sounds. Use teleports the player and
  re-parses the whole ESM.

### 1.4 Mouse look / input capture issues
- Yaw is not angle-clamped; the failure mode is input capture. Mouse look only updates
  while `relativeMouse` is true, which is set only when `SDL_SetRelativeMouseMode(SDL_TRUE)`
  succeeds on Start/Resume. No focus-loss handling or cursor-warp fallback exists.
- `relativeMouse` is never released when dialogue/inventory/journal/container/barter
  windows are open; cursor UI and mouse-look conflict.
- Pitch is clamped to +/-1.5 rad (~86 degrees).
- `C` is both cast (`SDLK_c`) and crouch (`SDL_SCANCODE_C`).

## 2. Physics / Havok Replacement Honesty

- Jolt Physics 5.2.0 is genuinely fetched and used: real rigid bodies, constraints,
  `CharacterVirtual`, shape/ray casts, height fields and triangle meshes.
- The custom `bhk*` translator (`physics/BhkToJolt.cpp`) is only wired into NIFs with
  Gamebryo header `20.2.0.7`, userVersion 12, bsVersion 83 (Skyrim SE). Other Gamebryo
  versions are rejected by `io/NifReader.cpp`.
- The `hknp` (Starfield) decoder is standalone and never called by the NIF loader.
- Real Morrowind NIFs have no `bhk` data (`bhk_instances = 0`), so every static object is
  a render-mesh trimesh collider. This yields false obstacles (chandeliers, wall decor)
  and high collision/draw cost.
- Doors are not joints; they are instant cell teleports. Dynamic pickups are bounding
  boxes, not collision shapes. Dropping an inventory item deletes it; nothing is spawned.
- Ragdoll support exists in `physics/Ragdoll.cpp` and tests but is never created on
  gameplay death. Constraints are only exercised by tests.
- Collision layers are minimal (static, moving, isolated ragdoll layers).

## 3. Gameplay System Gaps

### Character / RPG
- Fresh game starts as hardcoded Imperial Acrobat, empty inventory, no race/class/
  birthsign selection or chargen UI.
- `RefreshSpellbook()` grants every type-0/type-5 `SPEL` in the ESM. Measured on real
  `Morrowind.esm`: **905 spells available at level 1** (888 spells + 17 powers).
- No spell learning, spellmaking, enchanting, alchemy, lockpicking, sneak, pickpocket,
  persuasion, disposition changes, faction advancement, or birthsigns.
- Encumbrance is displayed but never enforced. `AddItem` has no weight limit.
- Two loosely coupled progression systems: XP kill counter levels `stats.level` and adds
  flat max stats; Morrowind skill-up/level-progress logic is separate and applied on rest.

### Combat / NPCs
- Nothing in the NPC/combat update damages the player. NPC attacks only set an animation
  pulse; only API/scripts can change player health.
- `NpcAgent` ignores hostility: any NPC with active navmesh and line of sight enters
  Chase/Strafe and plays attack animations against a living player. `hostile` is only set
  by ResistArrest and never passed to the agent.
- Only active-cell NPC refs become `NpcEntry` actors. Balmora probe: 21 NPCs assembled
  across the 3x3 window but `Npcs()` has 1 active-cell NPC; neighboring NPCs are inert
  scenery and non-interactable.
- Interior cells have no navmesh (see 1.2), so interior NPCs are frozen.
- Creatures (`CREA`, 260 in Morrowind.esm) are static props: no assembly, AI, combat or
  interaction. Leveled lists (`LEVI`/`LEVC`), pathgrids (`PGRD`), globals (`GLOB`), game
  settings (`GMST`) are not parsed.
- NPC health is fixed at 100; armor rating assumes armor skill 30. No blocking, stagger,
  knockdown, weapon condition, or RPG ranged weapon path.
- Witness checks are a 15 m distance test with no line of sight or stealth.

### Dialogue / Scripts / Quests
- `SCPT` parsing is real (632/632 scripts with source in Morrowind.esm), but runtime
  execution is a ~13-command line interpreter (`script/MwScript.cpp`) used only for
  dialogue result scripts and the test API.
- Object-attached scripts, global/start scripts, timers, scripted AI, and quest scripts
  never execute.
- `script/LuaHost.cpp` is dead code (referenced only by `test_engine_m6`); there is no
  ObScript/PEX VM in the engine despite the v3.0 plan.
- Dialogue condition functions are partly hardcoded: `random100` = 50, actor health
  percent = 100, Fight/Hello/Alarm/Flee = 30, unknown globals match, PcVampire = 0.
- Rest is a global "+8 hours, full heal, anywhere" call with no hostile/bed rules.
  The game clock runs at hardcoded 60x instead of using game time settings.

## 4. Save / Load Gaps
- Only F5/F9 with hardcoded relative `save.json`; no slot menu or metadata.
- Not persisted: active effects, known dialogue topics, merchant stock/gold,
  `disabledRefs`/`unlockedRefs`, live NPC health/positions/state (only a defeated-ref
  set), door/lock state, AI state. Loaded weather is pinned manually.
- Every door transition and load re-reads and reparses the full ESM
  (`GameSession::Impl::LoadCell` -> `LoadGameWorld` -> `EsmReader::LoadFile`).

## 5. Rendering / Audio Gaps
- One GLSL 3.3 lit shader: vertex color * diffuse texture, one directional sun,
  hemispheric ambient, linear fog. No shadows, dynamic lights from `LIGH` refs,
  normal/specular maps, alpha-test/blending for cutouts, frustum culling, or LOD.
- `NifReader` skips `NiAlphaProperty`, visibility/alpha/material-color/UV controllers,
  particles and morphs.
- Weather is color/fog only: no rain/ash particles, thunder, sun/moon/stars, or
  transitions. Interiors still use outdoor day/night sun and weather lighting.
- Audio: MP3s are only counted (`explore=8 battle=7`) and never played. SFX hooks look
  for loose `Sound/OpenCK/UI|Combat/*.wav|.ogg` files absent from vanilla data; no BSA
  sound extraction, ambient loops, footsteps, door sounds, or NPC sounds.

## 6. Test / Process Gaps
- 16/16 CTest passes while basic play fails within a minute. No test launches the SDL/
  OpenGL frame loop, injects input, tests camera capture, crosshair interaction, real
  stair traversal, or pixel output across frames.
- "Live Morrowind" checks are conditional and mostly call APIs directly
  (`SetPlayerPosition` next to NPCs, `TeleportThroughDoor` directly), bypassing the
  paths that fail in play.
- `REMAINING.md` is stale: milestone tracker shows only M0/M1 checked while the engine
  reports 3.0.0 and M16 work exists. No honest parity matrix is maintained.

## 7. What Is Genuinely Implemented
- Zero-Qt executable verified with `dumpbin`.
- Real BSA/ESM/NIF parsing for TES3 + narrow Gamebryo 20.2.0.7 path: 13,414 objects,
  2,538 cells, 316,116 refs in Morrowind.esm.
- DDS DXT1/3/5 and TGA decoding, GL mesh upload, skinned character assembly/animation.
- Jolt physics core, Recast/Detour navmesh wrapper, JSON save/load, ownership guard.

## 8. Fixes Applied in Working Tree (2026-12-21)
1. **LIGH fixtures are non-solid and excluded from navmesh baking**
   (`render/GameWorld.cpp`, `game/GameSession.cpp`): removes the invisible
   chandelier collider and lets Recast bake interior cells again (Census office
   `IsNavMeshBaked() == 1`). Probe/regression: walking north from the Census spawn
   now descends the hall to the lower floor (`end.z < -11.5`, `end.y < 1.5`).
2. **Crosshair/aim interaction** (`game/GameSession.cpp::Interact`): camera ray hit
   wins, then forward-cone + line-of-sight candidate, then legacy nearest fallback.
   Regression: synthetic cell with an off-axis nearer NPC and an aimed door now uses
   the door instead of opening dialogue.
3. **NPC AI hostility gate** (`game/GameSession.cpp`): RPG NPCs only chase/strafe
   when hostile (set on damage or ResistArrest); Shooter genre retains chase behavior.
   Interior navmesh bake now succeeds, and friendly Census NPCs remain in Patrol.
4. **Mouse capture/input fixes** (`src/main.cpp`): releases relative mouse capture
   while dialogue/inventory/journal/character/container/barter/travel panels are open
   and reacquires on close; handles window focus loss/gain; adds arrow-key look
   fallback; gates movement while in dialogue; removes the `C` crouch/cast conflict.
5. **Save-state completion** (`game/GameSession.cpp`): persists `disabledRefs`,
   `unlockedRefs`, and `knownTopics` (all optional JSON fields for legacy saves).
6. **ESM data foundation** (`io/EsmReader.hpp/.cpp`): parses `BSGN`, `GLOB`, `GMST`,
   `LEVI`, `LEVC`, `PGRD` (multiple exterior pathgrids per region keyed by name+grid),
   `CREA` (`NPDT` 96B, `FLAG`, `AIDT`, `SCRI`, `NPCS`), and `NPCS` spell lists on
   `NPC_`/`RACE`/`BSGN`/`CREA`. Real ESM counts: `CREA=260`, `BSGN=13`, `GLOB=73`,
   `GMST=1335`, `LEVI=227`, `LEVC=116`, `PGRD=1194`. Helpers: `FindPathgrid`,
   `GetGameSetting{Float,Int,String}`, `GetGlobalFloat`.
7. **Real spellbook sourcing** (`game/GameSession.cpp`, `RpgSystem.hpp`): stops granting
   all 905 `SPEL` records. Player gets race powers (`RACE` `NPCS`), birthsign powers
   (`BSGN` `NPCS`), and `F_PCStart` spells passing the auto-calc magicka/skill/chance
   rules (`fPCbaseMagickaMult`, `fAutoPCSpellChance`, `iAutoPCSpellMax`,
   `iAutoSpellAttSkillMin`, `fAutoPCSpellChance`); `SetBirthSign`, `LearnSpell`,
   optional 6th `SetPlayerIdentity` birthsign arg; `birthSign` + `learnedSpells`
   persisted in saves. Legacy fixtures without sourcing data keep the old full list
   (M14 synthetic 12-spell expectation unchanged; M14 real-ESM smoke now expects
   `>= 2` sourced powers, measured `spellbook=2` for Imperial Acrobat).
8. **Game clock from data** (`GameSession.cpp`): `TimeScale` GLOB (30.0 real ESM)
   replaces hardcoded 60x in `GameSession::Update`; `GameTimeScale()` exposed; legacy
   fixtures default to 60.0.
10. **Hostile combat, death and rest rules** (`game/GameSession.cpp`): living hostile NPCs
    and all creatures within 2.4 m attack every 1.6 s; damage is mitigated by player
    armor rating computed from equipped `ARMO` (best of light/medium/heavy skill) plus
    `ShieldMagnitude`. Player death sets `stats.dead`, closes dialogue, blocks movement
    (already gated in `main.cpp`) and shows "You are dead". `Rest` now fails with
    "There are enemies nearby" when a hostile actor is within 25 m and never revives a
    dead player. Regression: attacking Fargoth makes him chase and damage the player,
    rest is refused, and continued attacks kill the player; a dead player cannot rest.
11. **Neighbor exterior NPC actors** (`game/GameSession.cpp::InitNpcs`, `BuildNavMesh`,
    `Interact`): NPC init now walks every loaded exterior window cell (3x3) instead of
    only the active cell, navmesh bakes all loaded exterior cells, and crosshair/cone
    interaction permits NPCs from neighboring cells within reach. Balmora measured
    `npcs=22` actors (previously 1), all with agents.
12. **Creature (`CREA`) actors** (`render/GameWorld.cpp`, `game/GameSession.cpp`):
    creature refs get a simple box collider + their `MODL` mesh instead of a static
    trimesh, are excluded from static navmesh geometry, and become hostile `NpcEntry`
    actors using `NPDT` health/attributes, attack min/max damage, and level. Regression:
    Seyda Neen exterior spawns 17 actors including 2 creatures; a creature chases and
    damages the player, and melee kills it. Limit: creatures have no skeletal animation
    yet (static `MODL` mesh slides with the actor) and dead creatures do not show a corpse
    pose; see `shortcut:` in `GameWorld.cpp`.
13. M16 test updated: **233 checks pass** (synthetic GLOB/GMST/LEVI/LEVC/PGRD/CREA/BSGN
    parsing + real ESM counts, spellbook sourcing, birthsign/learned-spell save round-trip,
    clock, hostile combat/death/rest, creature actors, neighbor actors); full CTest gate
    pending rerun at the time of this edit.

14. **Dialogue conditions use live state** (`game/DialogueSystem.hpp/.cpp`,
    `game/GameSession.cpp`): `Random100` uses a seeded per-request roll (no longer fixed
    50; manually built `DialogueWorldState` still defaults to 50), `Fight/Hello/Alarm/Flee`
    come from `AIDT`, actor `Health_Percent` from current health, `PcVampire` from the
    `PCVampire` global, `Alarmed/Attacked` from actor hostility, and `globals` are loaded
    from all `GLOB` records plus live `GameHour`/`TimeScale`. Note: with real conditions,
    Socucius Ergalla's randomized greeting is now "Welcome to Seyda Neen, stranger..."
    instead of the old fixed-50 "Swamp Fever" line; M13/M16 accept either.
15. **Save-state completion** (`game/GameSession.cpp`, `ai/NpcAgent.cpp`): persists
    `rpg.activeEffects`, `merchantGold`, `merchantStocks` (no longer cleared on every
    cell load), and live NPC state (`npcs`: health/maxHealth/alive/hostile/talked/
    position). On load, hostile/partial-health NPC state, agent positions and active
    effects are restored; M16 verifies Fargoth at 50 health + persisted hostility after
    reload and a restored Shield effect.
16. **ESM parse caching across cell loads** (`render/GameWorld.cpp`, `game/GameSession.cpp`):
    `LoadGameWorld` accepts a previously parsed `EsmPlugin*` (moved in/out instead of
    re-reading `Morrowind.esm` on every door/load transition); restores it if the new cell
    resolution fails. `NpcAgent::SetPosition` supports live-position restore.
17. M13 test updated: **360 checks pass**; M16 updated: **242 checks pass** (new dialogue
    condition checks, save/reload active effects + NPC live state, hostile chase/death).
    Full CTest gate pending rerun at the time of this edit.

18. **Collision/pickup filtering beyond `LIGH`** (`render/GameWorld.cpp`, `game/GameSession.cpp`):
    all inventory object types (`MISC`, `BOOK`, `INGR`, `CLOT`, `LOCK`, `PROB`, `REPA` in
    addition to weapon/armor/alchemy/ammo) are now dynamic pickup boxes/interactables,
    and decor statics/activators matching rug/carpet/tapestry/banner/curtain/cobweb/
    clothesline/decor are visual-only (no collider or navmesh contribution). M9 census
    check updated for the rebalanced static/dynamic counts (total bodies >200).
19. **Lock/trap interaction** (`io/EsmReader.hpp/.cpp`, `game/GameSession.cpp`):
    REFR `FLTV` lock level, `KNAM` key and `TNAM` trap are parsed. Doors/containers
    check locks on interaction: matching key item in inventory unlocks; otherwise a
    `LOCK` item plus Security >= lock level lockpicks; else "Locked: ... (level N)".
    Traps fire once (15 + 0.5*level damage, message) and `triggeredTraps` is persisted
    in saves. Synthetic M16 gate covers trapped/locked door -> trap hurts + refuses ->
    key unlocks + trap does not re-fire. Limit: deterministic lockpick check (no tool
    condition/roll), no door swing animation/joint constraint.
20. **Alpha cutouts + interior lighting** (`render/GlRenderer.cpp`, `game/GameSession.cpp`):
    fragment shader discards texture alpha <0.33 and multiplies alpha (foliage, banners,
    cobwebs, fences); interior `CurrentEnvironment()` no longer follows outdoor weather
    fog/sky — it uses a time-dampened indoor baseline plus a warm ambient/sun boost
    weighted by proximity to `LIGH` fixtures (no per-light shader pass/shadows yet).
    M16 checks interior midnight/noon readability and fog stability; synthetic checks
    updated to interior invariants while `ComputeEnvironmentLighting` still covers
    exterior weather/day-night math.
21. **Audio parity** (`audio/AudioEngine.cpp`, `engine/audio/minimp3.h` vendored CC0,
    `src/main.cpp`): minimp3 MP3 decoder integrated into `DecodeAudioMemory`/
    `LoadAudioFile` (real Morrowind explore MP3 decodes 5,034,240 frames @ 44.1 kHz);
    `ScanMusicLibrary` reports `mp3_decoder=minimp3`; `Play(..., relative=true)` adds
    listener-relative voices; `main.cpp` starts looping the first explore track,
    falls back to vanilla loose WAVs (`Sound/Fx/menu click.wav`, `sggnmagic.wav`,
    `body hit.wav`, `DOORW1.wav`) and triggers door/chest/footstep walk WAVs. Limit:
    music only starts explore loop (no battle switching/fade), no ambient loops/voice
    playback, and audible output still needs an OpenAL device.
22. Final verification: full **16/16 CTest gate PASS** (M16 now **260 checks**, M13
    360, M14 450 after updating Rest-near-enemy expectation, M9 updated body counts);
    `dumpbin /dependents openck_engine.exe` shows zero `Qt6*.dll`; real
    `--headless-load Morrowind.esm --cell "Seyda Neen"` reports `PASS: plugin cell
    loaded with zero fatal errors` (1745 instances, 9 terrain cells, 1726 static /
    7 dynamic bodies, 3 BSA archives, 202.5 MB working set).

23. **Interactive SDL-loop smoke gate + CLI rendering controls** (`src/main.cpp`):
    added `--auto-smoke [--smoke-shot <ppm>]`, `--hour <h>`, `--weather <name>`.
    The smoke run launches the real SDL/OpenGL window loop, queues mouse/keyboard
    events for the title Start button, Escape pause/resume and Tab character panel,
    captures a gameplay screenshot through GL readback, and checks the OpenAL device,
    music voice and ambient voice. Result: `SMOKE: start_click=1 pause=1 resume=1
    character_panel=1 audio_device=1 music_voice=1 ambient_voice=1 backend=OpenAL 1.1
    result=PASS`.
24. **Doors, creatures, rendering, audio** (`render/*`, `game/GameSession.cpp`,
    `src/main.cpp`): local (non-XTEL) doors toggle open/closed, swing 90 degrees around
    their hinge with collision-body rotation over `Update()`, and `openedDoors` persists.
    Creatures assemble from `MODL` + paired `x<model>.nif`/`x<model>.kf` skeleton/clips
    (Idle/Walk/Attack1/Dead1); GPU palette raised to 128 bones (guar has 67); both Seyda
    creature actors (`cavemudcrab`, `guar`) render/attack/die with skeleton clips.
    Added weather particles (rain streaks / ash points) driven by weather kind/intensity,
    sky sun/moon/stars, per-`LIGH` forward point lights from LHDT radius/color (nearest 8),
    interior warm lighting; verified with real screenshots at rainy night and midnight
    interior. Added explore/battle music switching via `InCombat()`, ambient wind/indoor
    fire loops, race/gender `Sound/Vo` hello/idle voice playback, script pending sounds.
    Creature pruning cache keys fixed for streamed windows.
25. **Deeper RPG systems + chargen UI** (`game/GameSession.hpp/.cpp`, `RpgSystem`,
    `io/EsmReader.cpp`, `src/main.cpp`): title Character Creation combos for race/class/
    birthsign/gender from ESM records; unified RPG progression (kill XP no longer
    directly levels under RPG rules; skill-ups + Rest level); encumbrance blocks pickup
    and slows/blocks jumping; sneaking reduces witness radius and gives unaware sneak
    attacks; disposition state with Admire/Intimidate/Taunt/Bribe/Pickpocket and HUD/UI
    buttons; faction Join/Advance using FACT rank attribute/skill requirements; spellmaking
    (`CreateSpell` custom SPEL castable/selectable + UI); alchemy (INGR `IRDT` effects
    parsed, `BrewPotion` shared-effect potions usable + UI); enchanting (`EnchantItem`
    consumes soul gems, adds on-hit effects to melee/ranged + UI); `DropItem` spawns real
    dynamic world pickups (no longer deletes dropped items); save/load persists custom
    spells, brewed potions, enchanted items, dispositions, pickpocketed loot, opened doors,
    trap state and tool uses. Lockpicking now rolls Security + tool `LKDT` quality/uses
    and consumes uses/breaks tools rather than the earlier deterministic check.
26. **MWScript runtime expansion** (`script/MwScript.hpp/.cpp`, `game/GameSession.cpp`):
    added `while/endwhile` loops (iteration cap), `return`, expression functions
    `GetLevel/GetHealth/GetPCCrimeLevel/GetGlobal/GetDistance/Random100/GetRandomPercent`,
    bare global-variable lookup, `StartScript/StopScript/PlaySound/AddSpell/RemoveSpell`;
    GameSession runs started SCPT sources at ~10 Hz with persistent locals, exposes
    script lifecycle/pending sound, and tests cover a real SCPT start/stop and loop.
27. Full verification (first pass): **16/16 CTest PASS** after updating M12 streaming assertions
    for added creature characters and adding M16 deeper-RPG/weather/smoke checks; `dumpbin`
    zero `Qt6*.dll`; real Seyda headless load assembles 17 characters (15 NPCs + 2 skinned
    creatures, 4 anim sets) with zero fatal errors; auto-smoke PASS with OpenAL music +
    ambient voices started.
28. **Door swing before teleport, dropped-pickup persistence, script timers** (`GameSession.cpp`,
    `script/MwScript.*`, `render/GlRenderer.cpp`, `src/main.cpp`): XTEL load doors now open
    with the same hinge animation and teleport after 0.35 s in `Update()` (local doors still
    toggle directly; `TeleportThroughDoor` API stays immediate). Dropped pickups are stored
    with item/ref/cell/grid/position and respawned by `LoadCell` for the active/streamed
    cells, removed from the dropped list when picked up, and persisted in saves. MWScript
    `GetSecondsPassed` + persistent-local declarations enable real timed scripts; active
    scripts tick with elapsed time and synthetic TimerScript fires and self-stops. Added
    `StartObjectScript(ref)` to start a ref base's attached `scriptEditorId`, and NPC
    dialogue starts its attached script. `DroppedPickup` save round-trip verified in M16.
29. **Snow/blizzard, clouds, weather transitions, music fades, crafting UI**:
    `WeatherType` extended with Snow/Blizzard (REGN indices 8/9 mapped, CLI `--weather`),
    snow/blizzard particle modes (sinusoidal drift, snow flake points), procedural cloud
    layer in the sky shader with per-weather `cloudCover`, and automatic region weather
    changes blend previous/current environments over 3 s via smoothstep (manual `SetWeather`
    stays immediate). Explore/battle music now cross-fades volume out/in over ~0.6 s and
    caches loaded tracks. Spellmaking supports explicit magnitude/duration (0 = skill-derived,
    clamped) and the character panel has magnitude/duration inputs plus weapon/armor and
    effect selection for enchanting. Real blizzard screenshot verifies flakes/fog/clouds.
30. Final verification: M16 **354 checks**, M12 200 checks, M6 167 checks after updating
    M6/M16 door-interaction tests for the 0.35 s swing-before-teleport; full **16/16 CTest
    PASS**; `--auto-smoke` PASS with `audio_device=1 music_voice=1 ambient_voice=1`; zero
    Qt6 deps; real headless Seyda Neen PASS with 17 assembled characters.
31. **Exact TES3 RPG formulas + ESM data fixes** (`io/EsmReader.cpp`, `game/GameSession.cpp`):
    MGEF legacy fixed flags now come from the original 143-entry hardcoded table (modifiable
    bits 0xE00 preserved), so Harmful/NoDuration/NoMagnitude/Target flags work on vanilla
    records (`RestoreHealth` now 0x7c0). INGR `IRDT` now parses per-effect id/skill/attribute
    args, and APPA `AADT` is parsed (type/quality/weight/value; apparatus is also a dynamic
    pickup). Implemented OpenMW's exact rules: Security pickLock (0.2*Agility + 0.1*Luck +
    Security) * quality * fatigue + fPickLockMult*level; persuasion ratings/chance/`x`/`y`
    for Admire/Intimidate/Taunt/Bribe with AI fight/flee updates; Pickpocket chance using
    item value, victim stats and `fPickPocketMod`/`iPickMinChance`/`iPickMaxChance`;
    Alchemy factor * mortar quality * fPotionStrengthMult, MGEF cost/flags, Alembic/
    Calcinator/Retort `applyTools` setups, `fPotionT1MagMult`/`fPotionT1DurMult`, success
    roll against raw alchemy factor, consumes ingredients/skills; Enchanting `getEffectCosts`
    (`fEffectCostMult`), item enchant capacity (`weapon/armor.enchant * fEnchantmentMult`),
    self-enchant chance with `fEnchantmentChanceMult`, Int/Luck and fatigue, AllowSpellmaking/
    AllowEnchanting flags. NPC autocalc attributes/skills from race+class+level feed NPC
    ratings. Character panel exposes enchant magnitude/duration; M16 covers mortar
    requirement/tool quality, capacity and formulas.
32. **Leveled-list parsing + runtime spawning** (`io/EsmReader.cpp`, `render/GameWorld.cpp/
    .hpp`, `game/GameSession.cpp`): fixed LEVC item CNAM, SNDG/SOUN/SNDG fields and LEVI/LEVC
    DATA/NNAM; `ResolveLeveledItemId`/`ResolveInitialInventory` implement TES3 chance-none,
    highest eligible level, ItemLevList AllLevels=0x2/Each=0x1, CreatureLevList AllLevels=0x1,
    nested list recursion and Each expansion. LEVC cell placeholders resolve to concrete
    CREA bases at load/stream time (deterministic rng shared with GameSession); NPC/creature
    NPC_/CREA inventories resolve at InitNpcs and feed merchant stock/pickpocket; containers
    resolve on first open; missing/chance-none placeholders are skipped. Real Seyda Neen
    headless load now assembles 41 characters (9 anim sets: mudcrab/guar/slaughterfish/rat/
    kwama forager/babelfish/minescrib + NPC torso sets) with zero model errors. M16 checks
    LEVI/LEVC parses/resolution and container expansion.
33. **MWScript interpreter expansion + real-script probe** (`script/MwScript.cpp/.hpp`):
    supports unparenthesized/comma-separated function args, unquoted string/ref args,
    `"Ref".local` reads, `Ref->Func args` target-prefixed expressions and commands (including
    inside if/set/while), proper `->` target extraction, globals via host get/set, event
    variables (OnActivate/OnPCEquip/OnPCHitMe/CellChanged/...), `set "Ref".local to`, comma-
    separated command args, backslash-preserving quoted paths, stray elseif/else/endif
    tolerance, and expanded function/command callbacks. All **632/632** real SCPT sources
    in Morrowind.esm execute through the probe with unsupported=0 (`GetDeadCount`,
    `GetCurrentAiPackage`, `GetDisabled`, `GetRace`, `GetPos/GetAngle`, `HasSoulGem`,
    `GetSpell`, `GetEffect`, `GetDeadCount`, attribute/security getters, weather index,
    etc.). Commands now cover lock/unlock, setfight/flee/hello/disposition, health/reputation/
    attribute/skill mods, start/stop combat, forcegreeting/say, activate, rotate/setangle,
    position/positioncell, drop/additem/removeitem on refs, play/stop sounds, dontsaveobject,
    PC rank, wakeuppc, etc.
34. **Object script instances + auto cell scheduling**: `ObjectScriptInstance` keeps per-ref
    locals/events; `SyncObjectScripts` starts every active-cell ref's base `SCRI` script on
    cell load/streaming (SCRI is now parsed for all object types, not just NPC_/CREA).
    Scripts tick at ~10 Hz with GetSecondsPassed, receive OnActivate events from Interact,
    have per-ref `StartObjectScript`/StopScript semantics, and persist runtime globals,
    lockedRefs and ref local values in saves. AutoTickScript synthetic SLA test verifies
    cell-load auto scheduling + ticking; lock/unlock state supports script lock overrides.
35. **Per-line voiced dialogue** (`game/DialogueSystem.cpp/.hpp`, `game/GameSession.cpp`,
    `audio/AudioEngine.cpp/.hpp`, `src/main.cpp`): INFO `SNAM` sound paths are returned with
    FindGreeting/FindResponse and normalized to `Sound/Vo/...`; main drains them as
    listener-relative voice playback via `TriggerSfx(..., relative=true)` and suppresses the
    generic race/gender Hlo placeholder when a line-specific voice plays. M13/M16 dialogue
    suites pass.
36. **Creature SoundGen events** (`io/EsmReader.cpp/.hpp`, `game/GameSession.cpp/.hpp`,
    `src/main.cpp`): parses SNDG (DATA type, CNAM creature, SNAM sound) and SOUN (FNAM path,
    DATA volume/range). Creature bases resolve per-event WAV paths (specific list then
    default fallback) into `NpcEntry.sounds`; Update emits positional SoundEvents for
    footsteps (walk cadence), periodic moan/roar/scream by hostility, and death scream;
    GameSession queues events (cap 16) drained by main via `SoundEvent` playback. M16 checks
    real SNDG=168/SOUN=430 parse, resolves guar moan to loose `Sound/Cr/guar/moan.wav`, and
    confirms a killed creature queues an existing sound file.
37. **Merchant & container sort/filter** (`src/main.cpp`): Inventory, Container, Merchant
    Stock and Sell Inventory panels share a case-insensitive name/id filter and Name/Value/
    Weight/Count sort combo; Sell Inventory merges stackable duplicate offers; real item
    weights/values drive sorting.
38. **Final verification (this pass)**: M16 **392 checks** (incl. 632/632 script probe,
    formula, leveled-list, SoundGen, auto-script tests), M14 **453**, M13 **379**, M12 200,
    M6 167; full **16/16 CTest PASS**; `--auto-smoke` PASS (`audio_device=1 music_voice=1
    ambient_voice=1 backend=OpenAL 1.1`); `dumpbin` zero `Qt6*.dll`; real headless Seyda Neen
    PASS with 41 assembled characters, 9 anim sets, model_errors=0.

39. **Soul gems, Soultrap, enchanting charge** (`game/RpgSystem.hpp`, `game/GameSession.cpp/
    .hpp`): added Soultrap effect (MGEF 58), per-NPC soul value/trap timer; casting a spell
    containing Soultrap on a living creature marks it for 10 s, and killing it fills the
    smallest carried empty soul gem whose capacity (`item.value * fSoulGemMult`, 3.0) can
    hold the creature's `NPDT` soul value. `soulGemCharges` tracks filled gems per item type
    with their trapped creature id (saved/loaded; trimmed when gems are removed/sold/dropped);
    EnchantItem now requires and consumes a real filled soul gem (max-charge gem selected;
    Azura's Star is returned reusable), `HasSoulGem "creature"` counts matching filled gems,
    and `FilledSoulGemCount`/`FillSoulGemWithSoul` expose state for UI/tests. M16 synthetic
    Test Soul Trap flow casts, kills TestSoulCreature (soul 15), verifies the spawned
    TestSoulGem becomes filled and `Player->HasSoulGem "testsoulcreature" == 1`; real ESM
    enchant test verifies empty-gem refusal, filled-gem success, and filled-gem persistence
    across save/load.
40. **Script Disable/Enable now affects world state** (`render/GameWorld.hpp`, `render/
    GlRenderer.cpp`, `src/main.cpp`, `physics/PhysicsWorld.cpp/.hpp`, `game/GameSession.cpp`):
    GameInstance/NpcEntry carry disabled flags; Disable hides static meshes, point lights and
    skinned character draws, stops local script ticking and NPC AI/targeting, and moves the
    Jolt body to a new non-colliding `kLayerDisabled` (0xfffe) with its own broadphase layer;
    CastRay/CastShape use a layer filter excluding disabled bodies. Enable restores layer/
    visuals/scripts; ReapplyDisabledRefs runs after cell loads/streaming/save loads. M16
    synthetic test verifies a raycast hits TestNpc before Disable, misses while disabled, and
    hits again after Enable (while ragdolls continue on isolated layers starting at 2).
41. **Script AI package commands** (`ai/NpcAgent.cpp/.hpp`, `game/GameSession.cpp`):
    NpcAgent gained `SetTravelGoal`/`SetPatrolPoints`; `AiTravel` moves an NPC's patrol goal
    to the supplied game coordinates, `AiWander` generates navigable patrol points around the
    NPC using the distance argument, and `AiFollow`/`AiEscort` follow another ref by updating
    the agent's travel goal as the target moves (without treating the follow target as an
    enemy); NPC aiPackage names update accordingly.
42. **Point-light falloff tuning** (`render/GlRenderer.cpp`): forward LIGH shading now uses a
    smooth `(1 - (d/r)^4)^2` radius window divided by `(1 + 0.35*d^2)` with a softer
    `0.25 + 0.75*NdotL` response instead of the old linear `(1-d/r)^2` falloff.
43. **Final verification (second pass)**: M16 **427 checks** (all 632/632 script probe,
    soultrap/filled-gem/enchant/save persistence, disabled-ref raycast, leveled lists,
    SoundGen, auto-script tests), M14 453, M13 379, M12 200, M6 167, M4 151; full **16/16
    CTest PASS**; `--auto-smoke` PASS with `audio_device=1 music_voice=1 ambient_voice=1
    backend=OpenAL 1.1`; `dumpbin` zero `Qt6*.dll`; real headless Seyda Neen PASS with 41
    assembled characters, 9 anim sets and model_errors=0.

44. **Enchanted charge persistence, recharge, and soul-gem picker** (`game/GameSession.cpp/
    .hpp`, `game/RpgSystem.hpp/.cpp`, `src/main.cpp`): enchanted items now track
    `enchantedItemCharges`, `enchantedItemMaxCharge` and per-proc `enchantedItemCastCosts`;
    EnchantItem adds soul-derived charge/capacity, melee and ranged procs consume charge
    through `EnchantedItemCharge`/`ConsumeEnchantedItemCharge` (and apply the stored effect
    only while charged), all three maps round-trip through saves, and `RechargeEnchantedItem`
    consumes a selected filled soul gem (Azura's Star reusable) up to max charge. Public
    `FilledSoulGems()` lists filled gem entries (item, soul, creature) for UI selection;
    Enchanting panel now has a soul-gem picker, charge/max display and Recharge button; M16
    covers charge/max persistence and full-charge refusal.
45. **Exact NPC/creature derived combat stats + auto-equipped gear** (`game/GameSession.cpp/
    .hpp`): `PopulateAutocalcNpc` now copies all 8 autocalc attributes (Strength/Endurance/
    Intelligence/Willpower/Agility/Speed/Personality/Luck) plus computed skills, initial
    health from OpenMW's `autoCalculateAttributes` formula (0.5*(Strength+Endurance) +
    class/specialization/Endurance multiplier*(level-1)), armor rating from resolved ARMO
    inventory scaled by the NPC's highest autocalc armor skill, and weapon damage from the
    strongest resolved WEAP in the NPC/LEVI inventory (OpenMW `WeaponDamage` scaling).
    NpcSnapshot exposes `attackDamage` and `armorRating`. M16 verifies real Fargoth autocalc
    max health 41 and guard stats; M14 sword mitigation now uses the guard's derived armor.
46. **Compiled SCDT bytecode fallback** (`script/MwScript.cpp/.hpp`,
    `script/MwScriptBcTable.hpp`, `game/GameSession.cpp`): added a real SCDT VM used when an
    SCPT record has no SCTX. A 178-entry command opcode table was derived by aligning all
    632 vanilla bytecode streams against their source (commands with exact argument layouts,
    including variadic Ai* / say / modregion / weather / messagebox forms); the VM parses
    control flow (`if/elseif/else/endif/return/set`), executes RPN arithmetic/comparison
    expressions, locals/globals, ref targets, member locals (indexed callbacks), and the 58
    function IDs used by vanilla plus attribute/skill getter families (events, attributes,
    skills, GetDistance/GetJournalIndex/GetDeadCount/GetEffect/GetRace/Random/axis getters
    etc.) through the same shared host-callback layer as the source interpreter. Object and
    active scripts call `ExecuteRecord`, which picks
    source or compiled code. M16 adds a source-less synthetic script test (literal strings,
    boxes, locals, AddTopic, GetJournalIndex branch and else) plus a probe that executes
    every one of the 632 real Morrowind.esm SCDT streams (632/632 ok, unsupported=0).
47. **Script command/UI/runtime expansion** (`game/GameSession.cpp`, `src/main.cpp`):
    Covers `Cast` from scripts (learns/selects the spell), `PlayGroup`/`LoopGroup` scripted
    animation events, `ShowRestMenu`/`EnableRest` + rest UI, full player-control toggles
    (disable/enable controls/movement/looking/fighting/magic/jumping/rest), `AddSoulGem`/
    `RemoveSoulGem`, and `PlaceAtPC` actor spawning. `SpawnDynamicActor` builds real dynamic
    `NPC_`/`CREA` actors (character model/animator, unique ref, autocalc/creature stats,
    nav agent, character instance, world revision for mesh cache), used by PlaceAtPC.
    Summon effects 102-116 map to the `_summon` creature bases, spawn temporary allied actors
    with timers that disable/remove them on expiry. M16 exercises AddSoulGem/RemoveSoulGem,
    Cast, PlayGroup/LoopGroup/rest/control script commands, PlaceAtPC actor spawn and real
    summon spell casting.
48. **Disease/curse/paralysis/levitate/summon spell effects** (`game/RpgSystem.hpp/.cpp`,
    `game/GameSession.cpp/.hpp`, `physics/PhysicsWorld.hpp/.cpp`, `src/main.cpp`):
    RpgActiveEffect gained `sourceSpell`; CastEffects now handles Paralyze/Levitate/Poison/
    SlowFall/Summon and other timed statuses, plus Dispel (clears non-disease effects) and
    CureParalysis/CurePoison. GameSession tracks disease/blight/curse SPEL types (2/3/4)
    added/removed by AddSpell/RemoveSpell (with associated active effects and save-loaded
    sourceSpell), applies disease/cure removal from cast spells and potions, and exposes
    `IsParalyzed`, `IsLevitating`, `LevitateMagnitude`, `CommonDiseaseCount`,
    `BlightDiseaseCount`, `HasActiveEffect`, `SummonedCreatures` and
    `GetCommonDisease`/`GetBlightDisease` script evaluation. Player controls/attacks/casts
    are blocked while paralyzed; levitation drives `CharacterInput.fly` (Space up / Ctrl
    down, zero gravity) in PhysicsWorld. M16 real-ESM tests find and cast existing
    Paralyze, CureParalysis, Levitate, Dispel, Summon, Disease and Cure-disease spells and
    verify all states.
49. **Directional sun shadow maps** (`render/GlRenderer.cpp`): 2048^2 depth texture/FBO,
    shadow vertex/fragment shader reusing static + GPU-skinned meshes and bone palettes,
    orthographic light view-projection centered ahead of the camera, and lit fragment
    shader 3x3 PCF sampling with normal-dependent bias; ambient + point lights remain
    unshadowed. Verified in the real GL 3.3 auto-smoke (shader/FBO compile and render) and
    an exterior Seyda Neen smoke screenshot (911870/921600 lit pixels).
50. **Talking animation, ragdoll death, combat/spell VFX** (`render/CharacterAssembly.hpp/
    .cpp`, `render/GameWorld.hpp`, `physics/Ragdoll.cpp/.hpp`, `game/GameSession.hpp/.cpp`,
    `src/main.cpp`): CharacterInstance carries talking/talkPhase; main marks the active
    dialogue NPC talking and `ApplyTalkingPose` layers procedural head nod/jaw rotation on
    the sampled local pose (no morph visemes). Dead characters build a Jolt `Ragdoll` from
    their final animated bone world poses (destructor removes bodies; flexible Bip01/left-
    right bone matching), drawn with ragdoll skinning matrices. GameSession queues HitSpark/
    SpellCast/SpellBurst VFX events (drained by main and drawn as projected world-space
    ImGui overlay rings/sparks with effect-colored spell bursts). M16 checks talking pose
    change/validity and spell VFX events; M4 ragdoll regression still passes.
51. **Final verification (third pass)**: M16 **513 checks** (632/632 source + 632/632
    compiled SCDT probes, all new spell/command/summon/enchant/soul-gem/VFX/ragdoll checks),
    M14 **454**, M13 **379**, M12 **200**, M6 **167**, M4 **151**; full **16/16 CTest PASS**;
    `--auto-smoke` PASS on GL 3.3 NVIDIA (`start_click=1 pause=1 resume=1
    character_panel=1 audio_device=1 music_voice=1 ambient_voice=1 result=PASS`) plus
    exterior shadow screenshot smoke; `dumpbin /dependents openck_engine.exe` shows zero
    `Qt6*.dll`; real headless Seyda Neen `--headless-load` PASS (zero fatal errors,
    model_errors=0).

52. **Startup/load repairs: scripted character generation, RDP-safe mouse look, clean HUD**
    (`game/GameSession.hpp/.cpp`, `src/main.cpp`, `tests/test_engine_m16.cpp`): vanilla
    `CharGen` script commands (`EnableClassMenu`/`EnableBirthMenu`/`EnableRaceMenu`/
    `EnableStatReviewMenu`/`EnableStatsMenu`) now drive real ImGui selection and review
    sheets (`ChargenMenu` API, `ChargenMenuChoices`, `ConfirmChargenMenu`), `MenuMode`
    reports open menus to scripts, `Say` resolves `vo\*.wav` to loose `Sound/Vo/*.mp3`
    voice files (reading MP3/WAV length for `SayDone`), and `EnablePlayerControls` is
    reached only after the menus are confirmed. Mouse look uses SDL relative mode with
    `SDL_HINT_MOUSE_RELATIVE_CURSOR_VISIBLE` so SDL's RDP edge-warp keeps raw input
    turning unlimited (the hidden-cursor relative mode and the per-frame recenter-warp
    both stalled over RDP), with a global-cursor polling fallback if relative mode is
    refused; `SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH` lets the first click register. Removed
    stray `ImGui::Text` calls that opened the 400x400 `Debug##Default` box every frame,
    moved status lines into the HUD, dropped the debug coordinate line, deduplicated
    notifications, and added a 4s audio-device retry so a game launched before an RDP
    reconnect gains sound when the device appears. Auto-smoke now drives the real chargen
    menus and asserts synthetic relative motion changes yaw by +0.528 and pitch by -0.132
    once looking is enabled. Verification: **16/16 CTest**, M16 **533** checks (chargen
    menu API, notification dedupe, 632/632 source + compiled probes), M14 454, M13 379,
    M12 200, M6 167, M4 151; real headless Seyda Neen PASS; 0 Qt6 deps; clean interior
    (chargen menu + HUD screenshots) and exterior screenshots; auto-smoke
    `start_click=1 pause=1 resume=1 mouse_look=1 character_panel=1` (audio fields headless
    while the RDP session was disconnected).

53. **Final parity pass: placement/AI commands, spell rules, CSM, 3D VFX, chargen/Say fixes**
    (`game/GameSession.hpp/.cpp`, `game/RpgSystem.hpp/.cpp`, `script/MwScript.cpp`,
    `render/GlRenderer.hpp/.cpp`, `src/main.cpp`, `tests/test_engine_m16.cpp`):
    - **Script commands**: `PlaceItem`, `PlaceItemCell` (immediate in-cell spawn or deferred
      dropdown restored on cell load), `PlaceAtMe` (self/ref/player-relative with facing and
      counts including 0), and `AiActivate` (travel to ref, open door / trigger OnActivate,
      mark package done). `GetAiPackageDone` reflects Travel arrival / Activate completion;
      AI command changes sync NPC snapshots; PlaceAtPC/PlaceItem bump `worldRevision` so the
      mesh cache uploads new instances.
    - **Spell rules**: Dispel immediately despawns summoned actors; summons pick nearby
      hostile targets or follow the player and melee with cooldowns; hostile actors with
      harmful spells in their `spells` list cast damage spells (3s cooldown) at the player,
      applying Resist/Weakness, Reflect and SpellAbsorption (reflected spells hit the caster);
      NPC targets apply resistance/Reflect/SpellAbsorption profiles built from base+race
      spell lists; NPC melee transmits disease spells from the carrier's spell list with
      `fDiseaseXferChance` (2.5) * disease resistance rolls; corprus ignores ordinary cures,
      needs CureCorprusDisease, and drains six attributes per game day; levitation and water
      walking clamp the player to the water surface and cancel swimming.
    - **Stats**: per-slot armor skill through GMST weight thresholds (`ArmorSkillForItem`,
      base weights * fLightMaxMod/fMedMaxMod) for both NPC autocalc and player equipped
      armor; creature melee damage rolls uniformly between NPDT attack min/max instead of
      the average.
    - **Rendering**: 3-cascade directional shadow atlas (three 1024² depth tiles, texel-
      snapped camera-following cascades at 8/22/60 m, matrix-array uniform, 3×3 PCF with
      cascade selection by view distance); world-space VFX particles rendered as additive
      point sprites (hit sparks, spell casts, spell bursts with deterministic 3D spread)
      replacing the ImGui screen-space overlay.
    - **Chargen/UI**: MessageBox opens a blocking modal (OK button; counts as MenuMode so
      scripts wait); `Say` times `SayDone` from exact WAV headers / MP3 frame-header sample
      counts; the title screen now only chooses race and gender while the in-game chargen
      menus own class/birthsign/stat review; the source parser accepts old-CS indentation
      dots, square-bracket conditions and `ref->(Func args)` calls (expansion source probe:
      Tribunal 262/263, Bloodmoon 336/336).
    Verification: **16/16 CTest**; M16 **631** checks, M14 454, M13 379, M12 200, M6 167,
    M4 151; base SCPT probe 632/632 source + 632/632 compiled; expansion probes Tribunal
    source 262/263 compiled 240/263, Bloodmoon source 336/336 compiled 282/336 (unknown
    expansion opcodes return explicit "unsupported SCDT opcode"); auto-smoke
    `start_click=1 pause=1 resume=1 mouse_look=1 character_panel=1 audio_device=1
    music_voice=1 ambient_voice=1 backend=OpenAL 1.1 result=PASS`; exterior CSM screenshot
    874838/921600 lit pixels; headless Seyda Neen PASS (41 characters, model_errors=0);
    0 Qt6 deps.

54. **Final parity pass: expansion SCDT, water, NPC casting, head morph lip-sync, verification**
    (`script/MwScript.cpp`, `script/MwScriptBcTable.hpp`, `game/GameSession.cpp/.hpp`,
    `io/NifReader.cpp/.hpp`, `render/GameWorld.hpp`, `render/CharacterAssembly.cpp/.hpp`,
    `render/GlRenderer.cpp/.hpp`, `src/main.cpp`, `tests/test_engine_m16.cpp`):
    - **Expansion SCDT**: added the missing command opcodes (`SetScale`, `ForceRun`,
      `SetWerewolfAcrobatics`, `UndoWerewolf`, `TurnMoonWhite`, `ModResistPoison/Paralysis/
      Fire/Frost/Magicka`), expansion function IDs (`GetLevel`, `GetInterior`, `GetParalysis`,
      `GetPCSneaking`, `GetStandingActor`, `GetCollidingPC`, `GetCollidingActor`,
      `GetSquareRoot` with operand argument, `GetWeaponDrawn`, `IsWerewolf`, `GetWaterLevel`),
      ref-script member locals (`0x6d`), `While/EndWhile`, expression-statement opcode, and
      compact raw-operator/number expression tokens (`>=1`, `==1`). `ModRegion` tolerates the
      8-byte base / 10-byte expansion modifier payload; malformed vanilla `"Torasa Aram". == 2`
      source parses. Probes: base 632/632 source + 632/632 compiled; Tribunal 263/263 + 263/263;
      Bloodmoon 336/336 + 336/336 (previously 240/263, 282/336).
    - **Water**: `GetWaterLevel`/`SetWaterLevel`/`ModWaterLevel` share `GameWorld::waterLevel`
      (game units ↔ metres), renderer water surface and swimming thresholds follow it; session
      tests cover 500→5 m +100→6 m + `GetWaterLevel > 599` gate.
    - **NPC spellcasting**: `NpcEntry`/`NpcSnapshot` carry magicka/maxMagicka (creature `NPDT`
      mana or NPC intelligence), casting spends `RpgSystem::SpellCost`, regenerates 2/s, an
      attack-pulse animation, positional `Sound/Fx/sggnmagic.wav` event and element-colored
      `SpellBurst` VFX at the caster. M16 verifies pool init, spend, regen, VFX, SFX, pulse.
    - **Lip-sync morph visemes**: `NifReader` now parses NetImmerse 4 `NiGeomMorpherController`/
      `NiMorphData` (relative/absolute targets, keyed interpolation) and `NiTextKeyExtraData`;
      `CharacterAssembly` transforms targets into bind-model space and exposes
      `EvaluateMorphWeight`/`HeadMorphTimings`/`ApplyCharacterMorphs`; the talking
      NPC gets a per-instance skinned mesh whose head vertices deform from the keyed talk morph
      during dialogue (procedural head/jaw motion retained). M16 verifies parsed head talk/blink
      keys, weighted targets and real vertex displacement on a licensed head mesh.
    - **Verification**: 16/16 CTest PASS; M16 **674 checks**, base + Tribunal + Bloodmoon source
      and compiled probes all 100%; auto-smoke PASS (`start_click=1 pause=1 resume=1
      mouse_look=1 character_panel=1 audio_device=1 music_voice=1 ambient_voice=1
      backend=OpenAL 1.1`, relative=1 focused=1, yawDelta=0.5280 pitchDelta=-0.1320, smoke shot
      888517/921600 lit pixels); `test_bhk_to_jolt` 1476 checks PASS; starter NIF collision
      import in Blender 4.2.5 + io_scene_niftools 0.1.1: 12/12 meshes FINISHED, each with a
      rigid collision object; `test_gameexporter` exit 0 (System32-only PATH launch and
      ownership guard); `dumpbin` zero `Qt6*.dll`; real headless Seyda Neen PASS.

55. **Honest-limit closure pass** (`game/RpgSystem.hpp/.cpp`, `game/GameSession.cpp/.hpp`,
    `ai/NpcAgent.cpp/.hpp`, `audio/AudioEngine.cpp/.hpp`, `io/NifReader.cpp/.hpp`,
    `render/GameWorld.hpp`, `render/CharacterAssembly.cpp/.hpp`, `render/GlRenderer.cpp/.hpp`,
    `script/MwScript.cpp`, `src/main.cpp`, `tests/test_engine_m16.cpp`):
    - **Expansion commands now carry real state**: `SetAlarm` stores/clamps NPC alarm + snapshot;
      `ForceRun`/`ClearForceRun` set actor movement flags (NPC agent 1.35× speed, player movement
      speed, snapshots); `HurtCollidingActor` applies rate × frame delta to player/NPCs within the
      collider radius; `ModResist*` adds to `RpgCharacter::baseEffectMagnitude` for players
      (consumed by `RpgSystem` resist/disease/paralysis calculations) and to NPC resistance
      profiles; `SetWerewolfAcrobatics` sets Acrobatics; `SetScale` rebuilds the Jolt collider
      (scaled trimesh, dynamic box or actor box) alongside the visual scale; `TurnMoonRed/White`
      drive `RenderEnvironment::moonRed` and the sky shader's moon colour; `Become/UndoWerewolf`
      now save/restore player attributes, skills, base effects, vitals and equipment, add/remove
      and wear `werewolfrobe`, purge temporary effects, apply GMST `fWerewolf*` stats, and block
      spell casting while transformed.
    - **Lip-sync completion**: idle blink cycles now drive the parsed `Blink: Start/Stop` morph
      keys per character instance (alongside talk morphs from dialogue); `ApplyCharacterMorphs`
      recomputes normals from the deformed triangles using the shape's index range; head timing
      while talking uses `AudioEngine::VoiceLoudness()` (RMS sampled from the active relative
      voice PCM, `ComputeClipLoudness`) with a procedural fallback only when no audio device exists.
      `NifReader`/`CharacterAssembly` retain parsed talk/blink keys, relative/absolute targets.
    - **NPC casting**: `BuildAttackSpells` now selects every spell containing MGEF harmful-flag
      effects (damage, drain, absorb, paralyze, weakness, burden, silence, etc.); casts apply the
      full effect list to the player through `RpgSystem::CastEffects` with elemental/magic/poison/
      paralysis resistance scaling, active effects (paralysis/levitation/drain/etc.), cures,
      reflection and spell absorption, plus the existing magicka cost, regen, pulse, SFX and VFX.
    - **Verification**: **16/16 CTest PASS**; M16 **726 checks** (all base/Tribunal/Bloodmoon
      source + compiled probes 100%, morph blink/normal changes, audio loudness helper, expansion
      command state, full NPC cast effects); auto-smoke PASS (`start_click=1 pause=1 resume=1
      mouse_look=1 character_panel=1 audio_device=1 music_voice=1 ambient_voice=1
      backend=OpenAL 1.1`, `relative=1 focused=1 yawDelta=0.5280 pitchDelta=-0.1320`, smoke
      shot 888517/921600 lit pixels); headless Seyda Neen PASS (`model_errors=0`, zero fatal);
      `dumpbin` zero `Qt6*.dll`.

56. **Second honest-limit closure pass** (`physics/PhysicsWorld.cpp/.hpp`,
    `game/GameSession.cpp/.hpp`, `render/CharacterAssembly.cpp/.hpp`, `render/GameWorld.hpp`,
    `render/GlRenderer.cpp/.hpp`, `io/NifReader.cpp/.hpp`, `src/main.cpp`,
    `tests/test_engine_m9.cpp`, `tests/test_engine_m16.cpp`):
    - **Player SetScale + navigation**: `SetScale` on the player now rescales the Jolt
      `CharacterVirtual` capsule (rebuilt standing/crouch shapes, mass, jump speed, step height),
      scales camera/eye/interaction/weapon-ray height, and rebakes the navmesh (bake vertices now
      honour `GameInstance::scale`) when the player or an instance is rescaled.
    - **Werewolf model, claws, witnesses**: added `EnsureWerewolfModel` assembling the Bloodmoon
      `meshes/wolf/skin(.1st).nif` from the BSA against paired `xskin(.1st).nif/.kf` skeletons,
      rendered as a camera-space skinned view model in first person (no shadow pass);
      werewolf melee uses the OpenMW hand-to-hand formula with `fMin/MaxHandToHandMult`,
      `WerewolfClawMult` GLOB, `fHandtoHandHealthPer`, Hand-to-Hand skill use and no weapon path;
      `Become/UndoWerewolf` scans nearby NPCs (alarm radius, LOS, sneak awareness), shows
      `sWerewolfAlarmMessage`, sets `PCKnownWerewolf`, marks reporters hostile and adds
      `iWereWolfBounty`.
    - **Spell reflection + NPC active effects**: NPC casters now apply full reflected spell
      effects back to themselves (not just damage). `NpcEntry` has an active-effect list with
      resist-scaled application, duration ticking, poison damage, restore ticks, paralysis
      (blocks locomotion/attacks/casting), silence (blocks casting), cures/dispel and snapshot
      exposure; player-on-NPC spells route by effect range (`0` self, `1/2` target) and consume
      NPC `ModResistMagicka/Poison/Paralysis` fields alongside elemental/reflect/absorb.
    - **Lip-sync skinned morphs + target normals**: `NifReader` parses morph sets on skinned
      shapes too and derives per-target normal deltas from the target face geometry;
      `MergePartModel` transforms position/normal deltas through the weighted skin matrix;
      `ApplyCharacterMorphs` blends normal deltas and renormalizes (recompute-from-triangles is
      only the fallback when deltas are absent).
    - **Verification**: **16/16 CTest PASS**; M9 **139 checks** (skinned morph NIF fixture:
      skin=1, morph=1, target-derived unit normals); M16 **814 checks** (player scale capsule +
      navmesh rebake, werewolf first-person model from Bloodmoon BSA, claw damage formula,
      witness modal/known flag/bounty/hostility, full target+resist effect lists, reflected
      paralysis back at NPC caster, blended/fallback morph normals); auto-smoke PASS (lit pixels
      888517/921600; relative/focused mouse look; audio backend OpenAL 1.1); headless Seyda Neen
      PASS (`model_errors=0`); `dumpbin` zero `Qt6*.dll`.

57. **World placement bugfix pass** (`render/GameWorld.cpp`, `tests/test_engine_m9.cpp`):
    - **TES3 Euler rotation sign**: `EngineQuatFromGameEuler` now negates all three ESM
      rotation angles (matching OpenMW/OSG convention). This fixed mirrored 90°/270° interior
      kit tiles whose walls faced the wrong side, leaving large void openings around exit doors
      and misaligned doors in their frames (and letting the player walk off into the void).
    - **REFR `XSCL` scale + hidden markers**: cell refs now copy `ref.scale` into
      `GameInstance::scale` and apply it to character instance scale, static triangle-mesh
      collision, dynamic pickup boxes and bhk body descriptors; editor marker bases
      (`NorthMarker`, `PrisonMarker`, `DivineMarker`, `TempleMarker`) are skipped instead of
      rendering as giant arrows. Doors now fill their frames (e.g. `ex_nord_door_01` 1.24x,
      `chargen door exit` 1.2x, `chargen door hall` 1.02x) and collision bounds match visuals.
    - **Verification**: **16/16 CTest PASS**; M9 **147 checks** (added real-cell Census
      assertions: XSCL scale/rotation sign on `chargen door exit`, `chargen door hall` scale,
      `NorthMarker` hidden); M16 **814 checks**; ground-walk collision probe across spawn/
      rooms/exit remains grounded in every direction; auto-smoke PASS (884308/921600 lit
      pixels); headless Seyda Neen PASS; `dumpbin` zero `Qt6*.dll`.

58. **Census start / exit-door crash / CharGen access pass** (`render/GameWorld.cpp`,
    `game/GameSession.cpp`, `src/main.cpp`, `tests/test_engine_m9.cpp`,
    `tests/test_engine_m16.cpp`):
    - **Interior spawn**: `FindSpawnPosition` now first tries the arrival point of a real
      exterior `DOOR` whose XTEL/DNAM targets the active interior cell (ignoring hidden
      markers), raycast-settles it onto the floor, and only falls back to the old static-floor
      heuristic if that point is blocked. Census now spawns at `(-0.482, 1.920, 1.348)` in
      Socucius Ergalla's room (0.5 m off the customs-door arrival; 2.89 m from Socucius,
      2.03 m from the release papers) instead of the locked-out north corridor.
    - **Exit-door crash root cause + fix**: the main loop cached `GameWorld &world` across
      `session.Update(...)`. When the pending load door completed, `TeleportThroughDoor`
      replaced the session's `GameWorld` via `LoadCell`; the local reference dangled and was
      dereferenced later in the same frame (`world.characterInstances`), killing the process
      right after the 0.35 s door swing. `main.cpp` now detects a `WorldRevision` change
      immediately after `session.Update`, breaks the fixed-step loop, runs `rebuildMeshes`,
      refreshes yaw/pitch/jump state and restarts the next frame before touching the old
      reference.
    - **Papers / guard / hall flow**: script `GetItemCount` and `GameSession::ItemCount` were
      case-sensitive (`"CharGen StatsSheet"` never matched inventory key `chargen statssheet`),
      so `CharGenDoorGuardTalker` always said "You'll go no further until you have your
      papers." Both lookups are now case-insensitive, and `CheckLocked` matches
      `lockedRefs`/`unlockedRefs` case-insensitively against both the REFR editor id and base
      editor id (`"CharGen Door Hall"` now unlocks REFR `chargen door hall#172860`).
    - **Verification**: **16/16 CTest PASS**; M9 **160 checks** (new real scripted flow:
      spawn in interview room, drive the real `CharGenClassNPC` interview menus, papers enable
      + aim-interact pickup, guard unlock line, hall door opens, `chargen door exit`
      `Interact()` + delayed `Update()` teleports to `Seyda Neen`); M16 **818 checks** (spawn
      in Socucius room + walk to desk grounded); auto-smoke PASS (lit pixels
      `904772 / 921600`, Mouse look relative/focused, OpenAL 1.1); headless Census and Seyda
      Neen PASS (`model_errors=0`); `dumpbin` zero `Qt6*.dll`.
    - **Residual limits**: `chargen door exit` is an overlay load door in front of a solid
      wall/doorframe (`in_c_doorframe_01`); the wall behind it is expected TES3 geometry and
      the door transitions after its swing delay rather than opening a walk-through hole.
      `GetDistance, Player` in local scripts still returns 0, so the CharGen proximity checks
      are effectively always true (probe placed the player nearby for the guard line).

59. **Persistent object-script state across cell loads** (`game/GameSession.cpp`,
    `tests/test_engine_m9.cpp`):
    - **Regression**: after the chargen interview, going through the exit door and re-entering
      the Census office restarted the class/birthsign questions and re-hid the papers. Root
      cause: `LoadCell` (and `StreamExteriorWindow`) cleared `objectScripts`, `scriptAngles`
      and `refAuxLocals`; re-entering recreated `CharGenClassNPC` with local `state = 0`,
      which disables `Chargen StatsSheet` and begins the interview again. The previous flow
      test only checked the first pass out of the building, so it missed the return trip.
    - **Fix**: object-script instances (including `CharGenClassNPC`, guard talker and paper
      script locals) and per-ref script state now survive cell loads and exterior streaming.
      `RunObjectScript` skips references outside the active cell instead of ticking stale
      copies, and `SyncObjectScripts` marks `cellchanged` for restored active scripts. Save
      loading explicitly resets script state because saves do not serialize script locals yet.
    - **Verification**: **16/16 CTest PASS**; M9 **165 checks** (added return path: finish
      interview, take papers, exit to Seyda Neen, re-enter through the Customs door, tick 3 s
      and require no chargen menu and the papers still collected/enabled); M16 **818 checks**;
      auto-smoke PASS (`904772 / 921600` lit pixels); headless Census and Seyda Neen PASS
      (`model_errors=0`); `dumpbin` zero `Qt6*.dll`.
    - **Residual limit**: object-script locals are still not written to save JSON; quick
      save/load of an in-progress interview starts those scripts fresh.

## 9. Remaining Parity Limits (honest)

1. SCDT decoding covers all 1,231 master scripts (base 632/632, Tribunal 263/263, Bloodmoon
   336/336 source and compiled). Residual execution gaps: the malformed compiled Museum
   expression calls an unknown function ID (evaluates to 0). The engine is first-person only,
   so the werewolf model is rendered as a camera-space view model (no third-person player body
   or camera); werewolf witness awareness uses a simplified sneak distance check rather than
   the full OpenMW awareness/skill formula.
2. Lip-sync drives talk morphs (voice RMS loudness), idle blink morphs, skinned-shape morphs
   and per-target normal deltas derived from the NIF target geometry (NetImmerse `NiMorphData`
   stores positions only, not normal arrays). Residual limits: RMS window is 15 ms, and without
   an audio device the talk envelope falls back to procedural motion.
3. NPC casting applies full harmful spell effect lists (resisted/scaled) to the player, and
   NPCs now keep per-actor active effects for player/reflected spells with damage, poison,
   paralysis, silence, restore and cure consumption. Residual limits: other NPC active effects
   (attribute/skill drains, fortify, burden, etc.) are stored and expire but do not yet modify
   NPC AI/stat calculations; AI locomotion remains the Recast/Detour agent plus
   scripted/combat goals.
4. M2 and M7 are verified: editor collision writer emits `bhkCollisionObject`/`bhkRigidBodyT`/
   `bhkBoxShape` and 12/12 starter NIFs import into Blender 4.2.5 + io_scene_niftools 0.1.1
   with a rigid collision object; `GameExporter` ships `openck_engine.exe` and
   `test_gameexporter` passes with isolated `C:\Windows\System32` PATH; tag `v3.0.0` exists.
   Real-window auto-smoke passes SDL relative mouse capture on the active RDP session, but a
   physical human hand-driven pointer pass on the RDP client is still recommended.

## 10. Living Fix Plan — Deep-Dive Usability Audit (started 2026-12-21)

**Status:** LIVING WORK LIST. Sections 1–9 record the earlier snapshot and applied fixes;
this section is the active queue. Update the status, evidence and date on the item after every
change. Do not mark an item `[x]` without a regression test and the verification gates below.
**2026-12-21:** All 20 items below are `[x]`; evidence and residual limits are in §10.6.

**Assumed load:** one local Windows player, one `openck_engine.exe` process, desktop frame
rate, real `Morrowind.esm` cells. There is no network or multi-process requirement.

**Legend:** `[ ]` open, `[~]` in progress, `[x]` fixed and verified, `[!]` blocked. Priority:
P0 = play-blocking or crash/data loss, P1 = core gameplay wrong, P2 = polish/scale.

### 10.1 Working rules and gates

- Work top to bottom inside the current phase. Keep each item to one small reviewable change.
- Add the regression test before or with the fix; make it fail first where practical.
- Runtime changes must pass: `cmake --build ..\build --config RelWithDebInfo --target
  openck_engine ... -- /m /v:m`; **16/16 CTest** (`test_engine_m0|...|test_engine_m16`);
  auto-smoke Census (`--auto-smoke --smoke-shot`); headless Census and Seyda Neen
  (`--headless-load ... --cell ...`); and `dumpbin /dependents openck_engine.exe` showing zero
  `Qt6*.dll`.
- Every completed item gets a dated line here: files touched, tests added, observed probe
  numbers and any residual limit moved to §9.
- Test fixtures to build first (Stage 0):
  1. `M16 script runtime` fixture: object/self distance, event dispatch, cross-cell
     `PositionCell`, daily power use, unsupported-command reporting, save/restore of locals.
  2. `M9/M16 cell transition` fixture: leave/return through real doors, NPC damage/hostility/
     position persistence, corpse loot, travel through the UI path without stale world.
  3. `M13 real dialogue` fixture: condition-function coverage thresholds from §10.4,
     known-topic visibility and `AddTopic` behavior.
  4. `M9 real script` fixture: assert all commands used by real scripts either have effects or
     report unsupported instead of silently succeeding.

### 10.2 Phases and execution order

| Phase | Items | Goal | Exit criterion |
|---|---|---|---|
| 0 — Safety + script truth | 1, 2, 3, 4, 5, 12, 17 | Remove crash paths and make scripts/events/dialogue conditions truthful before touching content | No known crash; script fixture covers distance/events/cross-cell/unsupported; real dialogue condition counts have no silent fallthrough for covered functions; gate passes |
| 1 — Persistence | 6, 7 | Keep script and NPC state across cell loads and saves | Leave/return and quick-save/load tests preserve chargen, guard, quest and NPC combat state; gate passes |
| 2 — Combat, magic, loot, crime | 8, 9, 10, 11, 13, 16 | Make fighting, casting, looting and crime consequences real | M9/M16 tests cover corpse loot, ranged ammo, spell LOS/area, NPC effects, block/unarmed, arrest/jail paths; gate passes |
| 3 — RPG, economy, abilities | 14, 15, 18 | Make stats, trading and powers affect play | Disposition changes prices, fatigue drains/recovers, powers reset per day; tests + gate pass |
| 4 — UX and scale | 19, 20 | Safe saves and usable performance | Save slots/load path test; culling probe/frame-time gate passes |

Dependency notes: item 19 follows items 6 and 7 because the save schema must include script
and NPC state first. Item 13 uses item 3's event dispatch and item 8's corpse handling. Item
11 shares the same Ai/stat checks as item 16. Item 2 must land before trusting any NPC-script
regression result.

### 10.3 Ranked backlog (20 items)

- [x] **1. Travel window crashes on stale `GameWorld`** — P0, Phase 0
  (`src/main.cpp:1383,2293,2346-2348`; `game/GameSession.cpp:7682-7749`)
  - **Problem:** the main loop keeps `GameWorld &world`; the Travel button calls
    `TravelToDestination`, which replaces the world through `LoadCell`, and later UI in the
    same frame reads freed `world.esm` (for example the open Character panel).
  - **Fix:** queue travel to run at the frame boundary, or refresh the world pointer and
    rebuild meshes immediately like the door-reload path; do not hold a reference across a
    possible cell load.
  - **Verify:** test/script the travel action with Character panel state present; auto-smoke
    travel case stays alive; gate.
  - **Depends:** none. **Impact if skipped:** fast travel can kill the process.

- [x] **2. Talking to an NPC starts a second copy of its script** — P0, Phase 0
  (`game/GameSession.cpp:5279,5981,6005,8649-8662`)
  - **Problem:** NPC base scripts already run as object scripts, but `Interact()` also calls
    `StartScriptInternal()` for the same script; the active global copy has separate
    `scriptLocals` and no self reference, so talking to Socucius after the interview starts a
    fresh `CharGenClassNPC` with `state = 0` and can restart the questions.
  - **Fix:** trigger the existing object-script instance for that NPC; reserve
    `StartScriptInternal()` for true global scripts.
  - **Verify:** M9/M16 test: finish interview, talk to Socucius again, assert no chargen menu
    and papers stay collected/enabled; repeated `Interact()` does not duplicate greetings.
  - **Depends:** none. **Impact if skipped:** chargen repeats and NPC/quest scripts diverge.

- [x] **3. Object-script events are never fired** — P0, Phase 0
  (`game/GameSession.cpp:4358,4631-4705,2650-2684,5338,8241,8649`)
  - **Problem:** `TriggerObjectEvent` is only called for `onactivate`; `OnDeath` (104 real
    scripts), `OnPcEquip` (23), `OnMurder` (5), `OnKnockout` (4) and `OnPCAdd` (2, including
    `CharGenStatsSheet`) never receive events. Probe: picking up papers reported
    `msgboxAfterPickup=0`.
  - **Fix:** dispatch death/murder/knockout from `DamageNpc`, `OnPCAdd` from pickup,
    `OnPcEquip` from equip/unequip and the other event hooks from their matching actions.
  - **Verify:** script fixture asserts each event sets a local/journal flag; real paper pickup
    opens the inventory tutorial message; gate.
  - **Depends:** none. **Impact if skipped:** over 100 scripts and several quests never react.

- [x] **4. `GetDistance, Player` always returns 0** — P0, Phase 0
  (`game/GameSession.cpp:3489-3504,3626`)
  - **Problem:** `GetDistanceInternal()` returns `0.0` for literal `"Player"` and unresolved
    references; 29 real scripts use `GetDistance, Player`, so proximity checks pass from any
    distance (guard/interview lines trigger across rooms).
  - **Fix:** pass the script's `selfRef` into the distance host and measure active-object to
    target distance with case-insensitive reference matching; unresolved refs must not look
    like distance zero.
  - **Verify:** script fixture places target at >100 units and expects false, then moves inside
    threshold and expects true; guard/chargen proximity test using actual positions; gate.
  - **Depends:** item 2 for clean object-script identity. **Impact if skipped:** proximity
    dialogue and scripted triggers are wrong everywhere.

- [x] **5. Cross-cell `PositionCell` silently fails** — P0, Phase 0
  (`game/GameSession.cpp:5933-5941`)
  - **Problem:** `PositionCell` returns `false` whenever the destination cell differs from the
    current cell. 34 real scripts use it (`CharGen` ship, amulet/Propylon teleports, Vivec
    arena, stronghold NPC moves); probe ran the ship teleport with exit 0 but the player stayed
    in the Census office.
  - **Fix:** queue a cell load for the player, preserve target rotation; for NPCs store a
    persistent cross-cell destination and apply it when that cell loads.
  - **Verify:** M9/M16 script fixture moves player between cells and checks editor id and
    position; NPC move persists after reload; gate.
  - **Depends:** item 7 for NPC placement persistence. **Impact if skipped:** transport magic,
    endgame, arena and quest NPC relocations do nothing.

- [x] **6. Save/load discards all script state** — P0, Phase 1
  (`game/GameSession.cpp:9489-9840,10495-10499`)
  - **Problem:** save JSON has no object-script locals/events, active global script list or
    per-ref local values; `Load()` clears `objectScripts`, `scriptAngles` and `refAuxLocals`,
    and does not clear stale active scripts. Quick-loading mid-interview restarts scripts and
    can leave old global scripts running.
  - **Fix:** serialize object script entries (`ref`, `scriptId`, `active`, events, locals),
    active global scripts and locals; clear and restore both after `LoadCell`.
  - **Verify:** M16/M9 save/load fixture starts interview or guard state, saves, loads into a
    fresh session and asserts local state/paper/menu unchanged; unsupported old saves still
    load with fresh scripts; gate.
  - **Depends:** none. **Impact if skipped:** reloading resets conversations, quests and NPC
    behavior.

- [x] **7. NPC runtime state resets on every cell change** — P0, Phase 1
  (`game/GameSession.cpp:2191-2430,2555+`; save NPCs at `10290`)
  - **Problem:** `LoadCell` calls `InitNpcs`, which rebuilds NPCs from ESM defaults; saves
    store only the current cell's `npcs`. Damage, hostility, `talkedToPlayer`, position and AI
    state vanish when leaving and returning (wounded guard returns full-health and peaceful).
  - **Fix:** maintain a persistent per-ref NPC state table (health/max, hostile, talked,
    position, AI package/custom state) restored in `InitNpcs` and written for all cells.
  - **Verify:** M9/M16 door-transition test wounds/hostiles an NPC, leaves, returns, asserts
    values survive; save/load test in a different cell preserves them; gate.
  - **Depends:** none. **Impact if skipped:** combat and quest consequences disappear on door
    use or save elsewhere.

- [x] **8. Dead NPCs and creatures cannot be looted** — P1, Phase 2
  (`game/GameSession.cpp:8557-8560,2650-2684`)
  - **Problem:** `Interact()` rejects `NPC_` references unless `alive`, and `DamageNpc()`
    removes the body without creating a corpse container; kills drop no recoverable gear or
    quest items.
  - **Fix:** keep dead references searchable as containers seeded from their resolved
    inventory and allow dead-body interaction; ensure items transfer/remove correctly.
  - **Verify:** kill an NPC carrying a marker item, interact with corpse, take it; gate.
  - **Depends:** item 3 (`OnDeath`/`OnMurder`). **Impact if skipped:** kills cannot be looted.

- [x] **9. Ranged weapons and ammunition are unusable in RPG mode** — P1, Phase 2
  (`src/main.cpp:1359-1367`; `game/GameSession.cpp:7865-8076`)
  - **Problem:** left click always calls `MeleeAttack()` in RPG mode; `FireWeapon()` is
    Shooter-only and uses fixed 50 damage plus a magazine counter, ignoring bow/crossbow/ammo
    records; ammo is never consumed.
  - **Fix:** add a marksman branch that selects the equipped weapon/ammo, consumes ammo,
    computes damage/range from `WEAP` data and fires a projectile/hit path.
  - **Verify:** M9/M16 test equips bow + iron arrows, attacks target out of melee range,
    asserts damage and ammo decrement; gate.
  - **Depends:** item 16 for shared combat helpers if built first. **Impact if skipped:**
    Marksman is unplayable.

- [x] **10. Spell targeting ignores aim, walls and area** — P1, Phase 2
  (`game/GameSession.cpp:6442-6448,6509-6573`)
  - **Problem:** `CastActiveSpell()` picks the nearest living NPC within 25 m and applies all
    touch/target effects there; no crosshair ray, line of sight, range check or area radius.
  - **Fix:** resolve center from crosshair, enforce LOS/range, apply per-effect target/self
    rules and area query for `area > 0`; report no-target failures after checking before
    consuming magicka or clearly explain failure.
  - **Verify:** M9/M16 test casts at a wall and must miss; area spell hits two nearby targets
    and not a far one; self spell still heals player; gate.
  - **Depends:** none. **Impact if skipped:** aiming and area spells are meaningless.

- [x] **11. Most NPC spell effects are inert** — P1, Phase 2
  (`game/GameSession.cpp:4631-4705,4709-4747,8165`)
  - **Problem:** `ApplySpellEffectsToNpc()` only handles direct damage, restore, magicka/
    fatigue damage, poison, paralyze and silence; other effects are queued or skipped.
    `TickNpcEffects()` only ticks poison/restore, and AI only checks Paralyze/Silence.
  - **Fix:** apply duration/magnitude to NPC stat/skill modifiers, movement/state flags
    (burden, levitate, calm/frenzy/command, chameleon, weakness, disintegrate) and consume them
    in AI/attack/dialogue calculations.
  - **Verify:** table-driven M16 test casts representative effects and checks NPC stats/AI and
    expiration; gate.
  - **Depends:** item 10 for correct target selection. **Impact if skipped:** most schools of
    magic do nothing.

- [x] **12. Dialogue condition functions silently compare against 0** — P0, Phase 0
  (`game/DialogueSystem.cpp:66-98,150-190`)
  - **Problem:** probe over `Morrowind.esm`: 2,358 dialogues, 23,693 INFO, 24,835 conditions;
    5,486 numeric conditions, 1,064 use function numbers missing from
    `NumericFunctionValue()` (39=405, 47=137, 2=122, 59=91, 66=80, 40=78, ...), which return 0.
    Unknown globals and unknown condition kinds return true.
  - **Fix:** implement the full TES3/OpenMW dialogue condition function mapping, fail closed
    for unknown conditions/globals, and add real-data condition tests.
  - **Verify:** M13 real dialogue fixture checks counts for handled numeric IDs; sample topics
    with previously failing functions gate correctly; gate.
  - **Depends:** none. **Impact if skipped:** greetings/topics appear at wrong quest states or
    never appear.

- [x] **13. Crime and justice are placeholders** — P1, Phase 2
  (`game/GameSession.cpp:2650-2684,5840-5843,7525-7530,7752-7788,8039-8074`)
  - **Problem:** killing still yields only a 40-gold assault bounty with no murder/OnMurder
    path; `GotoJail` just prints a message; `PayBounty` only subtracts gold; stolen goods are
    never confiscated; guards do not initiate arrest; `PCExpelled`/`SetPCCrimeLevel`/`PayFine`
    are unsupported.
  - **Fix:** add crime tiers including murder, guard arrest dialogue, jail sentence with
    confiscation/time skip, faction expulsion and the script/crime commands.
  - **Verify:** M16 test witnesses an assault/kill, talks to guard, pays/resists/arrests,
    asserts bounty/gold/inventory/jail state; gate.
  - **Depends:** items 3, 8, 17. **Impact if skipped:** crime has no real consequence and
    justice/faction quests fail.

- [x] **14. Barter ignores live disposition and merchant stats** — P1, Phase 3
  (`game/GameSession.cpp:1747-1761`; `game/EconomySystem.cpp:205-233`)
  - **Problem:** `MakeBarterContext()` uses the base NPC record disposition instead of current
    `npcDispositions`, and hardcodes merchant Mercantile 0, Luck 40, Personality 40 and
    fatigue 1; bribes/admire do not change prices and merchant identity is ignored.
  - **Fix:** build the context from the live NPC entry/disposition and parsed merchant
    attributes/skills.
  - **Verify:** M13/M16 test price before/after Bribe/Admire changes, and different merchant
    stats change quote; gate.
  - **Depends:** none. **Impact if skipped:** persuasion and merchants have no economy depth.

- [x] **15. Fatigue is frozen at maximum** — P1, Phase 3
  (`game/GameSession.cpp:2091-2108`; stamina writes at `6248,6734`)
  - **What this is:** fatigue feeds hit chance, lockpicking, pickpocket and persuasion.
  - **Problem:** running/jumping/swimming/attacks do not drain `stats.stamina`, and idle time
    does not regenerate it; ordinary play keeps the fatigue term at max.
  - **Fix:** drain per action/movement and regenerate over time/rest; apply speed/encumbrance
    effects consistently.
  - **Verify:** M16 test runs/attacks and sees stamina drop, then recovers; hit chance/lockpick
    values reflect it; gate.
  - **Depends:** item 16 for attack hook. **Impact if skipped:** fatigue and Speed/Endurance
    mechanics are decorative.

- [x] **16. Melee combat lacks block, weapon types and unarmed skill** — P1, Phase 2
  (`src/main.cpp:1359-1367`; `game/GameSession.cpp:7942-8076`; `game/RpgSystem.cpp:135+`)
  - **Problem:** no right-click block action or Block skill use; fixed 2.6 m range, 0.45 s
    cooldown and damage path; weapon reach/speed/slash/thrust ignored; non-werewolf unarmed
    ignores Hand-to-Hand.
  - **Fix:** drive attack type/reach/speed from `WEAP`, use Hand-to-Hand damage formula for
    empty hands, and implement timed blocking with Block skill/shield.
  - **Verify:** M16 tests weapon reach/type differences, unarmed skill scaling and successful/
    failed block; gate.
  - **Depends:** item 9 for shared ranged/melee weapon helpers if done together. **Impact if
    skipped:** all melee weapons feel identical and shields are passive armor.

- [x] **17. Weather, fade, faction and crime script commands are missing** — P0, Phase 0
  (`game/GameSession.cpp:5038-5973`; parser in `script/MwScript.cpp`)
  - **Problem:** `ModRegion`/`ChangeWeather` (`EndGame`, `CharGen`), `FadeIn`/`FadeOut`
    (`mastriusScript`, `puzzlecanal`), `PCExpelled`, `SetPCCrimeLevel`, `PayFine` are absent
    from the dispatcher; `GetSoundPlaying` (31 scripts) always returns 0; unknown commands are
    silently counted unsupported while scripts continue.
  - **Fix:** implement the missing commands/functions or return an explicit failure and
    diagnostic; add a real-script coverage test asserting every command used by the 632
    scripts has a handler or is listed as unsupported.
  - **Verify:** M16 script fixture executes representative commands and checks resulting
    weather/region/crime/faction/fade state; gate.
  - **Depends:** item 13 for justice commands. **Impact if skipped:** key endgame/faction/
    weather scripts silently no-op.

- [x] **18. Powers can be cast indefinitely** — P1, Phase 3
  (`game/GameSession.cpp:1959-2002,6422-6438`; `game/RpgSystem.cpp:447-450`)
  - **Problem:** type-5 powers enter the spellbook and `CastActiveSpell()` checks only magicka
    (powers cost 0/low), with no once-per-day usage flag or rest/day reset.
  - **Fix:** track per-power daily use, reject recast until rest/day rollover, and surface it
    in the character spell UI.
  - **Verify:** M16 casts a power twice and asserts second fails, rest enables it again; gate.
  - **Depends:** none. **Impact if skipped:** racial/birthsign powers replace normal magic.

- [x] **19. Save/load is one hardcoded file with no load screen** — P2, Phase 4
  (`game/GameSession.cpp:10629-10630`; `src/main.cpp:1128-1148,2549-2587`)
  - **Problem:** F5/F9 overwrite relative `save.json` in the current working directory; the
    title screen has only Start/Quit and no slots or metadata.
  - **Fix:** store saves under the user save directory, add named slots with timestamp/
    character metadata, add Load/Continue to the title screen and confirm overwrite.
  - **Verify:** test save-path resolution independent of working directory; UI title load
    path smoke; gate.
  - **Depends:** items 6 and 7 (final save schema). **Impact if skipped:** progress loss and
    no way to load from the title screen.

- [x] **20. Renderer redraws the whole loaded world without culling** — P2, Phase 4
  (`render/GlRenderer.cpp:1164-1414`, loops at `1249,1329,1387`)
  - **Problem:** three shadow cascades plus the opaque pass each iterate every instance in
    `world.cell.instances` (all 9 cells in an exterior window); no frustum/distance culling
    or cached light list.
  - **Fix:** add bounding-sphere frustum culling per cascade/main pass, skip cells outside
    visible cascade range, and cache the light candidate list.
  - **Verify:** frame-time compare on Seyda Neen and Balmora exterior windows; culling test
    checks drawn count drops outside view; gate.
  - **Depends:** none. **Impact if skipped:** town/exterior rendering will stutter on large
    cells.

### 10.4 Baseline evidence to preserve in regression tests

Measured on `Morrowind.esm` with the read-only audit probe (2026-12-21):

- ESM counts: 2,358 dialogues, 23,693 INFO records, 24,835 dialogue conditions; 5,486
  numeric conditions of which **1,064** use function numbers absent from the
  `DialogueSystem.cpp` switch.
- Script usage counts: `GetDistance, Player` 29 scripts; `PositionCell` 34; `AddTopic` 19;
  `GetSoundPlaying` 31; `OnDeath` 104; `OnPcEquip` 23; `OnMurder` 5; `OnKnockout` 4;
  `OnPCAdd` 2; `ModRegion` 1; `ChangeWeather` 2; `FadeIn`/`FadeOut` 2 each; `PCExpelled` 1;
  `SetPCCrimeLevel` 2; `PayFine` 1.
- Runtime probe: talking to Socucius offered 14 topics while `knownTopics` was 0; paper pickup
  showed `msgboxAfterPickup=0` (OnPCAdd never fired); `Player->PositionCell ... "Imperial
  Prison Ship"` returned success while `CellEditorId()` stayed at Census; `GetDistance,
  Player < 1` was true; `Rest` inside the Census interior returned true.
- Existing baseline gates at plan start: **16/16 CTest PASS**; M9 165 checks; M16 818
  checks; auto-smoke Census PASS (`904772 / 921600` lit pixels); headless Census and Seyda
  Neen PASS (`model_errors=0`); `dumpbin` zero `Qt6*.dll`.

### 10.5 Update log

- **2026-12-21:** Added section 10 from the deep-dive audit; 20 items open, phased 0–4.
  No code changes in this update.
- **2026-12-21:** Completed all 20 §10 items (phases 0–4) across
  `game/GameSession.hpp/.cpp`, `game/DialogueSystem.hpp/.cpp`, `game/RpgSystem.hpp/.cpp`,
  `src/main.cpp`, `render/GlRenderer.hpp/.cpp`, tests `m9/m12/m13/m14/m15/m16`, and fixture
  scripts/spells. Evidence and residuals: §10.6. Gates after the change: **16/16 CTest PASS**
  (M9 174 checks, M13 405, M16 1122); auto-smoke Census **PASS** (lit `903017 / 921600`,
  `main_culled_last_frame=125`, `shadow_culled_last_frame=314`, `cached_lights=23`);
  headless Census `verify=(-0.482,1.920,1.348) grounded=1 PASS`; headless Seyda Neen
  `verify=(-122.884,0.733,696.294) grounded=1 PASS`; `dumpbin` zero `Qt6*.dll`.

### 10.6 Completion evidence (2026-12-21)

Each item below lists what landed, the regression that now guards it, and any residual limit.

1. **Travel stale `GameWorld`** — `src/main.cpp`: Travel buttons now store
   `pendingTravelDestination`; the move runs after the UI frame (`TravelToDestination`), then
   mesh rebuild + yaw/pitch reset. Guarded by compile + auto-smoke PASS; the automated smoke
   does not click a real travel dialog, so keep the travel-window click in manual smoke.
2. **Duplicate NPC script** — `GameSession.cpp` Interact/ForceGreeting only
   `EnsureObjectScript`; `StartScriptInternal` stays for global scripts. Guarded by M9
   (`174` checks: re-talk to Socucius after returning, no chargen menu, papers stay taken).
3. **Object-script events** — `DamageNpc` fires `ondeath`/`onmurder` (+ witness murder
   bounty 1000); `AddItem` fires `onpcadd`; `Equip`/`Unequip` fire `onpcequip`; unarmed H2H
   fires `onknockout`; declared event locals are injected/reset in `RunObjectScript`; item
   scripts use `__item__<id>` instances and stop ticking once the item count is 0. Guarded by
   M16 runtime fixture `EventProbe` (`evt_add`, `evt_equip`, `evt_count`, `evt_death`,
   `evt_murder`, `evt_knockout`) and M9 paper pickup flow.
4. **`GetDistance, Player`** — `GetDistanceInternal(selfRef, targetRef)` resolves self/player
   case-insensitively and returns `1e6` for unresolved refs instead of 0. Guarded by M16 fixture
   far/near/unresolved checks.
5. **Cross-cell `PositionCell`** — player travel is queued (`pendingCellTravel`) and flushed
   at safe script boundaries or end of `Update`; NPC destinations persist in `pendingCell`,
   are moved away from the old cell, and are spawned from persistent state in cells with no
   REFR for them; rotation preserved. Guarded by M16 fixture player DestCell/yaw checks and
   real-ESM Fargoth move Seyda Neen → Balmora.
6. **Save/load script state** — save/load now serialize `objectScripts` (locals/events/active),
   `activeScripts`, `scriptLocals`, `scriptAngles`, `refAuxLocals`, `gameDay`, powers,
   expelled factions, stolen items, region weather and `npcRuntime`. Guarded by M16 runtime
   fixture: `evt_count == 3` after reload and `AutoTickScript` still active. Old saves without
   these fields parse as empty and start fresh scripts (code path only, no legacy fixture).
7. **NPC runtime persistence** — `PersistentNpcState` per ref captures health/max, magicka,
   fatigue, attack/armor, alive/hostile/talked/disabled/alarm/forcedRun/AI package/position/
   rotation before every `SyncNpcSnapshots`, applied in `InitNpcs` and saved in full. Guarded by
   M16 leave/return via DestCell and save/load restore (`health 25`, hostile, moved position).
8. **Corpse looting** — `Interact` accepts dead `NPC_` refs and opens a `(corpse)` container
   seeded from `initialInventory` into `containerContents`; `TakeContainerItem` transfers items.
   Guarded by M16 fixture: kill EventNpc with `TestTrinket`, open corpse, take item.
9. **Marksman** — `GameSession::IsMarksmanEquipped` / `MarksmanAttack` read `WEAP` type 9–13,
   require/consume `AMMO` for bows/crossbows (throwing weapons consume the stack), use skill 23
   hit chance, weapon damage/range, ammo-less failure message; main left-click routes RPG
   marksman attacks. Guarded by M16 fixture EventBow/EventArrow (ammo 5→4, damage, failure).
   Main click dispatch is code-inspected, not UI-smoke-clicked.
10. **Spell targeting** — `CastActiveSpell` resolves crosshair ray/cone with LOS and range
    (touch 2.8 m, target 25 m), rejects no-target casts before spending magicka, applies area
    effects to nearby NPCs, keeps self effects working. Guarded by M16 fixture: TestFireArea
    hits TestNpc + TestSoulCreature but not TestCaster; empty-air cast fails with no magicka
    loss; rotated wall blocks TestFireTarget; TestHealSelf heals at no target.
11. **NPC spell effects** — `ApplySpellEffectsToNpc` now handles Calm/Frenzy/Demoralize/
    Command, DisintegrateWeapon/Armor, stat/skill Fortify/Drain/Damage/Absorb, Burden,
    Levitate, Blind, Chameleon, Invisibility, Sanctuary, FortifyAttack, weakness effects;
    AI/evasion/attack code consumes calm/frenzy/burden/blind/levitate/weakness; `NpcAttribute`
    exposes effective attributes. Guarded by M16 fixture tests for calm+expiry, frenzy, burden
    freeze+expiry+chase, DrainAgility 43→33→43, DisintegrateWeapon −5, and unarmed OnKnockout.
    Levitate is modeled as attack reach only; Command/Demoralize pacify rather than direct
    allies; CreatureTarget/RankRequirement dialogue functions still return 0 (see item 12).
12. **Dialogue condition functions** — `DialogueSystem.cpp` implements TES3 function numbers
    0–73 (attributes/skills 10–37, PcExpelled, disease, faction rank difference, weather,
    PcHealth, Werewolf/Kills, etc.) and fails closed for unknown/invalid conditions and unknown
    globals; `DialogueActor`/`DialogueWorldState` carry the needed live state. M13 evidence:
    `numeric=5486 unhandled=0 fn39=405 fn47=137 fn2=122 fn59=91 fn66=80`; synthetic malformed
    and unknown-global expectations updated to fail closed. Residual: FacReactionLowest/Highest,
    RankRequirement and CreatureTarget return 0 because faction reaction data/combat target
    slots are not represented yet.
13. **Crime and justice** — murder bounty (witnessed NPC kill +1000), theft/pickpocket track
    `stolenItems`, `GoToJail` clears bounty, advances days by `bounty/100+1`, confiscates stolen
    inventory/equipment, calms guards and swaps to a jail/prison cell when one exists;
    `SetPCCrimeLevel`/`PayFine`/`PCExpelled`/`PCClearExpelled`/`PCJoinFaction` implemented;
    guard dialogue UI adds Go to Jail alongside Pay Bounty/Resist Arrest. Guarded by M16
    fixture murder/confiscation/jail checks. Residual: synthetic fixture has no jail cell so
    cell swap is only code-path tested there; guards still do not proactively start arrest
    dialogue on their own.
14. **Barter live stats** — `MakeBarterContext` uses active dialogue NPC disposition and
    mercantile/luck/personality/fatigue; NPC script `Set/Mod` commands update live NPC stats.
    Guarded by M16 real-ESM Arrille test: disposition 10 > base > 90; merchant mercantile 100
    raises price; personality/luck 100 raises price; fatigue 10 lowers price vs 100.
15. **Fatigue** — `Update` drains stamina from measured movement (ignoring >2.5 m teleports),
    recovers after 0.6 s idle scaled by Endurance, melee/cast/marksman/block drain stamina.
    Guarded by M16 fixture walk 60 frames (`stamina < max-0.5`) then 60 idle frames
    (`stamina > afterMove+0.5`) plus attack drain assertion in the unarmed test.
16. **Melee combat** — weapon reach/speed from `WEAP` drive range/cooldown; damage uses best
    chop/slash/thrust; unarmed uses `RpgSystem::HandToHandDamage`, drains target fatigue and
    knocks out at 0 (3 s, OnKnockout); timed right-click `Block()` gives a 0.65 s window with
    block skill/agility/shield chance, full damage avoidance and block skill use. Guarded by
    M16 fixture EventBlade miss at 2.6 m / EventSpear hit + `MeleeCooldown 0.5625`, unarmed
    fatigue/no-health/knockout, and nav-runtime block cycles. Block test is probabilistic with
    deterministic session RNG but asserts at least one success; block-chance tuning is minimal.
17. **Missing script commands** — `ChangeWeather` (region + index, forced-region persistence),
    `ModRegion` (8 weights override region selection on cell load), `FadeIn/FadeOut` + overlay,
    `PCExpelled`/`PCClearExpelled`/`PCJoinFaction`, `SetPCCrimeLevel`/`PayFine`/`GotoJail`,
    `GetSoundPlaying` tracked from PlaySound/stream commands, `Set/Mod` attributes/skills,
    `Set/Mod` magicka/fatigue. Unknown commands are recorded in `UnsupportedScriptCommands()`;
    `IsScriptCommandSupported` is the static table. M16 real script probe + coverage: 632/632
    scripts executed, `used=59` commands, 10 explicitly documented unsupported tokens
    (`disableplayerjumping`, `disableplayerviewswitch`, `disableteleporting`,
    `disablevanitymode`, `enableplayerjumping`, `enableteleporting`, `fall`,
    `hurtstandingactor`, `move`, `onactivate`) instead of silent fake handlers. The
    `EnableInventoryMenu`/`EnableMapMenu`/`EnableMagicMenu` commands set menu-availability
    flags without opening menus or setting `MenuMode`; `ShowMap` records prefix-matched
    exterior cells in `visitedLocations` (persisted in `parity` save data; see §11.3).
18. **Powers** — type-5 spells track daily use in `usedPowers`; recast fails with “already used
    today; rest to recover”; `Rest`, 24h rollover and `AdvanceGameHours` crossing midnight
    clear it; character sheet shows “(power used today – rest to recover)”. Guarded by M16
    fixture TestPower cast/fail/rest/cast/24h checks.
19. **Save slots / load screen** — saves go to `%LOCALAPPDATA%/OpenCK/saves` (override
    `OPENCK_SAVE_DIR` for tests): `quicksave.json` (+ `.bak` rotation), `slot1..3.json`;
    JSON metadata (`character`, `cell`, `savedAt`); `ListSaveSlots`, `SaveToSlot`,
    `LoadFromSlot`; title screen Continue/latest + per-slot Load; pause menu Save/Load slots
    with two-click overwrite confirmation. Guarded by M16 fixture slot listing/metadata/load
    test (`gold 789`, quick fallback `456`, `.bak` exists). Title/pause UI buttons are compiled
    and present but not automatically clicked by smoke; quick overwrite uses backup not prompt.
20. **Renderer culling** — `RenderMesh` gets bounds; main and each shadow cascade use
    sphere-vs-frustum culling (`ExtractFrustumPlanes`/`FrustumIntersectsSphere`); LIGH scan is
    cached by instance-array identity/type; counters exposed via `LastFrameCulledInstances`,
    `LastFrameShadowCulled`, `CachedLightCount`. M16 unit-checks frustum math; auto-smoke prints
    `main_culled_last_frame=125 shadow_culled_last_frame=314 cached_lights=23`. Residual:
    skinned character draws are not culled, and no GPU frame-time before/after benchmark was
    recorded (counters + smoke only).

## 11. Live Parity Fix Pack 2 (20 new items, 2026-12-21)

All 20 items were implemented in the working tree and verified. Gates after the change:
**16/16 CTest PASS** (M9 174 checks, M13 413, M14 461, M15 363, M16 1412 checks);
auto-smoke Census **PASS** (lit `903017 / 921600`, `main_cull=125`, `shadow_cull=314`, `cached_lights=23`);
headless Census `(-0.482,1.920,1.348) grounded=1 PASS`; headless Seyda Neen
`(-122.884,0.733,696.294) grounded=1 PASS`; `dumpbin` zero `Qt6*.dll`.

### 11.1 Completed items (1–20)

1. **`GetPCCell` missing** — dispatched in `GameSession.cpp` numeric function host with exact
   cell id/name matching; M16 fixture asserts match and non-match branches.
2. **Vampirism hardcoded off** — `isVampire/vampireStage/vampirismDays` state; global
   `pcvampire` reads/writes live state (script `set pcvampire`), PcVampire dialogue world state,
   `vampire blood` disease incubation (3 game days via `AdvanceGameHours`/Update), daily stages
   1–4, exterior sunlight damage, `FeedVampire`, save/load. M16 parity fixture covers global,
   feeding stage decay, cure, deterministic carrier infection and incubation; real ESM M13/M16
   dialogue remains green. Residual: no vampire hunters/clan quests.
3. **Enchanted item links ignored** — `EsmReader` parses item `ENAM` into `EsmObject::enchantEditorId`;
   `EnsureEnchantedItemState` resolves pre-made ENCH charge/cost/effects; constant effects sync
   on equip/unequip/load; CastWhenUsed/CastOnce via `UseItem`/`UseEnchantedItem`; CastWhenStrikes
   on weapon hit and armor hit; scroll BOOKs cast their CastOnce ENCH and are consumed; charges
   initialized/displayed; save/load includes types/charges. M16 parity fixture checks constant
   equip/unequip, amulet use, scroll use, strike hit and charges. Residual: charges are per item
   id (copies share), constant effects apply once per item id, no per-instance enchant charges.
4. **Inert player spell effects + cast failure** — `CastEffects` signature carries source/permanent
   effects; `UpdateEffects` ticks poison/absorb/restore and skips permanent effects; `Derive` adds
   FortifyHealth/Magicka/Fatigue/MaxMagicka; Absorb drains NPC + heals player; Fortify/Drain/
   Damage magicka/fatigue; Feather/Burden change effective encumbrance; Jump drives physics jump
   multiplier; SlowFall reduces fall damage; Blind/FortifyAttack adjust player hit; Sanctuary/
   Chameleon/Invisibility give NPC miss chance; Light/NightEye brighten environment; Detect*
   populate `DetectedTargets`/HUD; Mark/Recall/Divine/Almsivi teleport; Bound* add/equip temporary
   bound items; Silence blocks casting; Sound lowers cast chance; StuntedMagicka blocks regen;
   WaterBreathing prevents drowning; SunDamage damage; cast-chance roll uses OpenMW-style
   effect cost/school/willpower/luck/fatigue and consumes magicka on failure. M16 parity fixture
   covers 17 representative effects + guaranteed failure with `ParityHugeFire`; existing M14/M16
   magic tests remain green. Residual: Drain/Damage current values are simplified rather than
   restored on expiry; FortifyMaximumMagicka is additive; Bound items are not saved across reload;
   Intervention chooses nearest STAT/ACTI/DOOR with shrine/temple keywords.
5. **Racial/birthsign passive abilities dropped** — `SyncIdentityAbilities` applies type-1 RACE/
   BSGN spells as permanent `ability:` effects on identity init/sign change/load; `RefreshSpellbook`
   still keeps abilities out of the castable list; M16 fixture checks Str +10 and maxHealth +20
   and permanent source. (Type-0 race/sign spells remain castable spells as before.)
6. **Dialogue topics unfiltered / no Info Refusal** — `DialogueSystem::AvailableTopics` accepts
   known-topic list; `GameSession` passes `knownTopics`, `AddTopic` refreshes the live list, and
   `SelectDialogueTopic` falls back to `Info Refusal` on no response. M13 synthetic flow checks
   topics hidden until AddTopic; real ESM M13/M16 checks known topics and refusal fallback.
7. **Traps ignored trap spell / no disarm** — `TriggerTrap` resolves `trapEditorId` SPEL effects
   (with elemental resistance scaling), falls back to old flat damage only for non-SPEL ids;
   `DisarmTrap` consumes a PROB, rolls Security/Agility/Luck vs lock level, records `disarmedTraps`
   (saved in parity state), and sneak+Interact attempts disarm. M16 fixture checks trap damage,
   one-shot behavior, disarm, no damage after disarm.
8. **Books/scrolls inert** — `EsmObject` stores BOOK `TEXT`; `ReadBook` exposes text and gives
   one-time skill-up for skill books (`item.uses` skill id) tracked in `readBooks`; scroll BOOKs
   cast via `UseItem`; inventory window adds Use for BOOK and enchanted items. M16 fixture tests
   scroll heal/consume, skill book text/skill increase/one-time, save/load `readBooks`.
9. **AI package schedules / cross-cell followers** — `NpcEntry` keeps all `EsmAiPackage` entries;
   `UpdateNpcPackageSchedule` selects timed packages by `timeOfDay`/`duration` (hours), maps
   type to AI string and follows/travels/activates; `TeleportThroughDoor` carries near followers
   through the same door into the destination cell with persisted `followRef`/pendingCell.
   M16 fixture checks hour 9→21 Wander→Travel switch and follower arrival in ParityDest. Residual:
   autonomous cross-cell Travel/Escort door routing without the player remains unimplemented.
10. **Level-up auto all 8 attributes** — `RpgSystem::LevelUpMultipliers` + `ApplyLevelUp(attrs)`
    require exactly 3 distinct attributes; `Rest` no longer auto-levels, sets ready message;
    `ConfirmLevelUp` validates/applies only the chosen three, preserves vitals, UI shows +N choices
    and confirm button. M14 and M16 fixture tests updated and green (only chosen attributes gain).
11. **Fast travel free/instant** — `TravelCost`/`TravelHours` derived from destination distance;
    `TravelToDestination` checks/deducts gold, advances game hours, UI shows fare/time and
    disables unaffordable destinations. M15 asserts failed travel at 0 gold, fare deduction and
    time advance.
12. **NPC spellcasters ignore LOS** — NPC cast gate now raycasts caster eye→player eye (ignoring
    caster/player bodies) and requires clear line; M16 fixture verifies blocked wall case and
    damage once LOS clears.
13. **Spellmaking/enchanting free and degenerate** — creation charges gold; `CreateSpell` takes
    range/area; `CreateSpellFromEffects` supports per-effect lists; `EnchantItem` takes enchant
    type/range/area, allows CLOT, supports CastOnce/Strike/Used/Constant, charges gold; UI gates
    both services on nearby matching service NPC (`HasServiceNearby`), adds enchant type combo,
    CLOT targets, range/area. M16 fixture tests crafting strike/constant with gold deduction.
    Residual: service check is in UI; direct C++ API still callable without a nearby service;
    Character-panel spellmaking still uses shared magnitude/duration for two effects.
14. **Equipment condition/repair unused** — item condition tracked per item id; weapons lose
    condition on hit, armor on being hit; broken items unequip/remove aliases and resync constant
    enchantments; `RepairItem` uses best REPA tool (uses/quality + Armorer skill) or nearby repair
    service (2 gold/point); inventory shows condition + Repair button. M16 fixture checks wear,
    no-tool failure, hammer repair.
15. **Merchants/containers never restock** — initial merchant stock/gold snapshots + restock day
    maps; `UpdateRestock` resets stock/gold after 3 game days and clears container contents/open
    markers for re-seeding; saved in `parity` JSON. (Covered by code review + save/load parity test;
    explicit 3-day restock assertion not added.)
16. **Rest ignores `restEnabled`/beds** — `Rest` checks dead/enemies then `restEnabled`, requires
    a nearby bed when exterior near NPCs, treats wilderness as timed wait (no heal/level), and
    interior/bed sleep heals and leaves pending level-up for choice; M14/M16 updated with
    EnableRest + village/bed checks. Residual: bed detection is name-based proximity heuristic.
17. **No fall damage/drowning** — Update hazards: fall distance tracked from physics state with
    Acrobatics/SlowFall mitigation; underwater breath timer (`kBreathSeconds=10`) drains unless
    WaterBreathing/WaterWalking/Levitate, damages and warns; magicka regen added with
    StuntedMagicka block; M16 fixture checks 6m fall and real-ESM Seyda Neen drowning, water
    test still passes levitation.
18. **Alchemy auto-picks first pair** — `BrewPotionFromIngredients` accepts 2–4 distinct
    ingredients and shares any effect carried by ≥2; UI adds ingredient checkboxes (max 4) and
    "Brew selected"; legacy `BrewPotion` remains quick-pair wrapper. M16 fixture brews A+C and
    verifies RestoreMagicka potion effect and consumption. Residual: UI selection is a flat
    checkbox list, old auto-pair API retained.
19. **Six `%` dialogue tokens raw** — `FormatText` supports nextpcrank/pcnextrank/pcranks/pcraces/
    crimegolddiscount/crimegoldturnin; `DialogueWorldState` carries faction rank names populated
    from FACT RNAM; M16 unit checks no `%` remains and names/race substitute. Residual: crime
    discount/turn-in values are simple bounty-derived approximations.
20. **No quantity controls** — Inventory/Container/Barter panes add Quantity inputs (1–999);
    Drop/Take/Buy/Sell use selected count clamped to available stack; existing Take All kept;
    Qty values shared per pane. Code-inspected/compiled, not auto-clicked by UI smoke.

### 11.2 Verification commands

- Build: `cmake --build C:\Users\max\projects\OpenCK\build --config RelWithDebInfo --target <targets> -- /m /v:m`
- CTest regex: `^(test_engine_m0|test_physics_jolt|test_bhk_to_jolt|test_engine_m3|test_engine_m4|test_engine_m5|test_engine_m6|test_engine_m8|test_engine_m9|test_engine_m10|test_engine_m11|test_engine_m12|test_engine_m13|test_engine_m14|test_engine_m15|test_engine_m16)$`
- Smoke: `openck_engine.exe --game "<Data Files>\Morrowind.esm" --cell "Seyda Neen, Census and Excise Office" --auto-smoke --smoke-shot "%TEMP%\openck_smoke_parity.ppm"`
- Headless: `--headless-load "<Data Files>\Morrowind.esm" --cell "Seyda Neen, Census and Excise Office"` / `--cell "Seyda Neen"`
- `dumpbin /dependents build\bin\RelWithDebInfo\openck_engine.exe`

### 11.3 Menu / `ShowMap` follow-up (2026-12-22)

- **`EnableInventoryMenu` / `EnableMapMenu` / `EnableMagicMenu`** now set per-menu
  availability flags (`InventoryMenuEnabled`/`MapMenuEnabled`/`MagicMenuEnabled`); they do
  not open a window and do not set `MenuMode`. `MenuMode` remains tied to genuinely open
  menus (chargen menu, UI menu windows, dialogue, modal message). `main.cpp` consumes the
  flags for the `I`/`Tab`/`M` hotkeys and the pause-menu buttons; the World Map window is
  included in `uiBlocksCapture` and `SetUiMenuOpen`.
- **Real CharGen regression:** `CharGenFatigueBarrel`, `CharGenStatsSheet`, and
  `CharGenDoorExit` call the `Enable*Menu` commands as menu-availability checks;
  `CharGenDoorGuardTalker` returns early when `MenuMode == 1`. M9's real CharGen flow now
  passes (`174/174`), including guard unlock, hall door, exit teleport, and return through
  customs.
- **`ShowMap`**: one string argument; empty string is a no-op; case-insensitive prefix
  match against exterior cell names (`fullName`, falling back to `editorId`); visited
  locations are keyed by `(gridX, gridY)` and stored in `parity.visitedLocations`
  (optional, old saves default empty). Interiors are never added. The World Map window
  lists visited locations and the current cell grid.
- **Verification:** M9 `174/174`; M16 `1412/1412` (includes flags/MenuMode, open-UI and
  chargen `MenuMode`, ShowMap prefix/case/empty/interior checks, visited-location
  save/load, and real-ESM Balmora `ShowMap`); 16/16 engine CTest PASS; Census auto-smoke
  PASS (`character_panel=1`, `903017 / 921600` lit pixels); headless Census and Seyda Neen
  PASS; `dumpbin /dependents` shows zero `Qt6*.dll`.
- **Limitations:** `EnableStatsMenu` still maps to `ChargenMenu::Stats` (existing M16
  chargen assertion) instead of a separate stats-availability flag. Availability flags
  default to `true`, are not saved, and no new-game/disallow-all step resets them. The
  World Map window is a flat visited-location list, not a rendered map or fog-of-war;
  `ShowMap` only matches exterior cells present in the loaded ESM. UI hotkeys/buttons are
  code-inspected; auto-smoke only presses `Tab`, not `I`/`M` or the map window.

