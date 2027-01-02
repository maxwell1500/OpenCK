# REMAINING.md — Everything left to make OpenCK truly functional

> **Single source of truth.** All previous planning/status/debt/roadmap/phase
> documents were reconciled against the codebase and deleted (2026-08-16).
> Anything not listed here is **done** or **intentionally closed** (see Â§6).
> Don't re-add work that's already shipped.
>
> Baseline on this machine: Release build clean, 168/168 CTest targets green,
> including the real-data gates that load Starfield.esm + Magnus.esm +
> Vvardenfell.esp; the full-scale untouched round-trip is zero-diff for all
> five game masters; GUI + CLI smoke tests pass.

## OpenCK v3.0 — Clean-Room Non-Qt Engine & Jolt Havok Replacement (ACTIVE)

> **Fresh-session entrypoint:** Read `AGENTS.md` and this section first. This
> is the single source of truth for v3.0 progress, parity honesty, anti-fake
> rules, and the current paste-ready prompt for cheaper worker models.
>
> **Current state (as of `885e210` / `v2.1.0`+):**
> - **Data pipeline:** `openck.exe` (Qt 6 Editor) emits real **Gamebryo `20.2.0.7` `.nif`**
>   (`bsVersion 83`, verified 12/12 in Blender 4.2.5 + `io_scene_niftools` v0.1.1),
>   Skyrim SE `formVersion=44` `.esm` (`TES4` Master flag `0x1`, `HEDR=1.70`, `INTV=1`,
>   `NPC_` `FULL` + `ACBS(24)`, `SPEL` `FULL` + `SPIT(36)`, `QUST` `DNAM(12)` +
>   `QOBJ(2)`/`FNAM(4)`/`NNAM`, `INFO` `VMAD` `ver=5, fmt=2` with `ScriptProperty::Object`
>   bindings), and real big-endian **PEX 3.2** `.pex` + `.psc` (`compileTopicInfoFragment`).
> - **Runtime gap:** `openck_player.exe` is still a **Qt 6 Widgets + OpenGL** app with
>   AABB collision and procedural bob/sway (NOT Bethesda's Gamebryo engine, NO Havok
>   SDK/runtime, NO `.hkx` behavior graphs, NO `bhkCollisionObject` blocks in starter
>   `.nif`s yet).
> - **v3.0 target:** Build **`openck_engine.exe`** — a **zero-Qt, clean-room C++17**
>   engine using **Jolt Physics (MIT)** as a Havok replacement (+ `bhk*`/`hknp` shape
>   translator), **SDL2**, **OpenAL Soft**, **Recast & Detour**, **Dear ImGui**, real
>   skeletal animation + `BlendTreeModel` state machine, and **Lua** alongside
>   `ObScript`/`PEX`.
> - **Honest parity expectation:** 90–95% parity on physics, character movement,
>   projectiles/raycasts, audio, and navmesh AI is realistic with Jolt + OpenAL +
>   Recast/Detour. Arbitrary retail Skyrim/FO4/Starfield compiled `.hkx` **behavior
>   graphs** are the hardest tail (~50–70% via progressive adapter; 100% clean-room
>   state machine for original creator games). Retail `.esm` + `.pex` files have
>   **not** yet been loaded inside retail `SkyrimSE.exe`, SSEEdit, or Champollion.

### v3.0 Global Anti-Fake Rules (Include in Every Worker Prompt)
1. **Zero stubs / fake fallbacks:** Never return `true`, empty vectors, or dummy
   values for unimplemented behavior. Never write custom `NNIF` or placeholder
   formats under Bethesda extensions.
2. **Zero Qt in `openck_engine`:** Must not link `Qt6Core`, `Qt6Gui`, `Qt6Widgets`,
   or `Qt6OpenGL`. Verify with `dumpbin /dependents` (zero `Qt6*.dll` entries).
3. **Strict file scope:** Edit only the files named in the active milestone.
4. **Independent verification required:** Build cleanly and pass real automated
   gates (unit tests, physics kinematics math, `dumpbin`, Blender NifTools, Python
   binary validators). Never claim pass without pasted stdout.
5. **Honest reporting:** Explicitly list every failure, limitation, or skipped check.

### v3.0 Milestone Tracker

- [x] **M0 — Engine Skeleton & Vendored Deps** *(DONE 2026-12-20 — notes below)*
  - `openck/engine/` with **Jolt Physics** (MIT), **SDL2** (zlib), **Dear ImGui** (MIT)
    via pinned FetchContent/vendored tags; `OPENCK_BUILD_ENGINE` option in `CMakeLists.txt`.
  - Gate: `openck_engine.exe --version`, `--headless-ticks 180`, `test_engine_m0.exe`,
    `dumpbin /dependents` shows **0 `Qt6*.dll`**.
- [x] **M1 — Jolt Physics Core & `CharacterVirtual`** *(DONE 2026-12-20 — notes below)*
  - `engine/physics/PhysicsWorld` (layers, fixed-timestep, `CharacterVirtual`
    stairs/slopes/jump/crouch, `CastRay`/`CastShape`, box/sphere/capsule/convex/mesh/heightfield
    rigid bodies, hinge/fixed/swing-twist constraints).
  - Gate: headless `test_physics_jolt` kinematics (`g = -9.81`), slope/wall, raycast
    triangle normal, and hinged door constraint limits.
- [ ] **M2 — Real `bhk*`/`hknp` Collision Translator & NIF Collision Writer**
  - Translate `bhkCollisionObject`, `bhkRigidBody`, `bhkBoxShape`, `bhkSphereShape`,
    `bhkCapsuleShape`, `bhkConvexVerticesShape`, `bhkMoppBvTreeShape`/`bhkCompressedMeshShape`,
    and existing `HknpPhysicsSystem` (`hknp`) into Jolt shapes.
  - Add real `bhkCollisionObject` + `bhkRigidBody` + collision shape emission to
    `NifBlockFile::saveGamebryoStaticMesh`.
  - Gate: Blender 4.2.5 + `io_scene_niftools` v0.1.1 imports starter `.nif`s with
    collision intact; `test_bhk_to_jolt` converts shapes cleanly.
- [ ] **M3 — Non-Qt Format & Rendering Layer**
  - Decouple `.esm`/`.nif` (reject `NNIF`!)/`.dds`/`.mat`/`.bsa`/`.ba2` loading from Qt;
    OpenGL 4.5 PBR-lite renderer, shadows, skybox, vertex colors, SDL2 raw mouse look.
  - Gate: renders `SunforgeTestGame` cells in `openck_engine.exe` with real Jolt
    floor/wall collisions (screenshot check).
- [ ] **M4 — Skeletal Animation, Ragdolls & State Machine**
  - GPU skinning (4 bone weights), `.kf`/glTF clips, clean-room `BlendTreeModel`
    state machine, Jolt `Ragdoll` collapse on death, progressive `.hkx` clip/skeleton adapter.
  - Gate: idle -> walk -> attack blend + physical ragdoll collapse verified by tests/frames.
- [ ] **M5 — Recast & Detour AI + OpenAL 3D Audio**
  - Bake 3D navmeshes (+ `NAVM` import), crowd steering, patrol/chase/strafe/cover AI;
    OpenAL Soft + existing `ogg`/`vorbis`/`xwma`/`fuz` decoders.
  - Gate: headless AI routes around obstacle wall & checks LOS; OpenAL decodes `.ogg`/`.wav`.
- [ ] **M6 — Gameplay, Dear ImGui UI, Lua + ObScript/PEX & Saves**
  - Port `GameRuntimeState` logic (Qt-free): stats/XP, inventory, quests, dialogue,
    doors, shooter reload/recoil/ballistics, Dear ImGui HUD/menus/settings, Lua +
    ObScript/PEX VMs, atomic JSON saves.
  - Gate: end-to-end automated simulation + manual playtest of Fantasy RPG and Sci-Fi
    Shooter starters with zero Qt DLLs.
- [ ] **M7 — Exporter Switchover, `GameOwnershipGuard` & `v3.0.0` Release**
  - Switch `GameExporter` to ship `openck_engine.exe` (retire Qt `openck_player.exe`),
    preserve `GameOwnershipGuard` anti-piracy blocking (`exit 2`), bump `VERSION 3.0.0`,
    pass CI + isolated `C:\Windows\System32` PATH launch, tag `v3.0.0`.

### Phase 5 — Starfield Space Loop & Non-Windows XWMA (5a–5h)

Single tracker for Phase 5; one local commit per sub-phase, strict order, no push.

- [x] **5a — ESM space data layer**: `EsmReader` STDT/PNDT/SUNP + GBFM `SAIA` capture, BETH high-word padding, `test_engine_phase5a_starfield_esm` (synthetic + optional retail via `OPENCK_TEST_STARFIELD_ESM`).
- [x] **5b — Star map**: render/select real star systems and planets from STDT/PNDT data.
- [x] **5c — Grav jump**: star-map target selection, jump range/cost and travel.
- [x] **5d — Ship power & damage model**: reactor/shield/hull/subsystem power allocation and damage.
- [x] **5e — Enemy ships & AI**: two real retail enemy `GBFM` templates, AI/combat behavior.
- [x] **5f — Docking & boarding**: docking ports, board/undock flow.
- [x] **5g — Landing, takeoff & gravity**: `PNDT` gravity to `PhysicsWorld::SetGravity`, landing/takeoff (boost packs/O2 hazards remain Phase 9).
- [x] **5h — Non-Windows XWMA backend**: runtime `dlopen` of `libavcodec`/`libavutil`, keep Windows WMF, no bundled/static codec.

### Phase 6 — Full Scripting (`Papyrus VM + Natives`, `ObScript`, `MwScript`, `VMAD`/`SCEN` & `Save/Load v3`)

Single tracker for Phase 6; one local commit per sub-phase, strict `6a → 6b → 6c → 6d → 6e` order, no push.

- [x] **6a — Upgraded `PexVm`**: multi-object call stack, inheritance/`CALLPARENT`, state switching (`GotoState`/`OnBeginState`/`OnEndState`), `PROPGET`/`PROPSET` custom getters/setters & cross-object access, persistent `lockedGuards` + declared `guards` validation, `constFlag`, object `CAST` & multi-hop `IS`, latent `Utility.Wait` coroutine suspension + `RegisterFor[Single]Update` timers & `DispatchEvent`, PEX 3.9 vs 3.12 disassembly.
- [x] **6b — Papyrus Standard Native Library + `GameSession` Host Wiring**: `callNative` dispatch (`Math`, `Utility`, `Game`, `Debug`, `Form`, `ObjectReference`, full `Actor` AVs/spells/combat/factions, `Quest` per-stage bitset/objectives/aliases, `Scene`, `GlobalVariable`) + persistent actor/quest/ref script pool.
- [x] **6c — `ObScript` Bytecode & Source VM**: TES4/FO3 `SCPT`/`QUST`/`INFO` `SCHR`/`SCDA`/`SCTX`/`SLSD`/`SCVR`/`SCRO`/`SCRV` parsing, `ObScriptVm`, `GameSession` wiring, retail `Oblivion.esm` & `Fallout3.esm` bytecode sweep.
- [x] **6d — `MwScript` & `SCDT` Parity**: fix `0x10dc`/`0x1138`/`0x56`/`0x6d`/`0x72`, `evalExpr` precedence/`&&`/`||`/unary`-`, missing commands, host fallback parity.
- [x] **6e — `VMAD` Multi-Fragment, Full `SCEN` Playback & `Save/Load v3`**: `QUST`/`PACK`/greeting/`INFO` fragment chains + aliases, live `Dialogue`/`Package`/`Timer` `SCEN` actions + `CTDA`/`COND` + `HNAM`, and `Save/Load v3` schema.

### Active Paste-Ready Worker Prompt — Milestone `M2`

When starting a fresh session or handing work to a cheaper model, paste the block
below. After it finishes, have a reviewer session verify the diff, build, tests,
and `dumpbin /dependents`, check off `M2` above, and replace this block with `M3`.

```text
TASK: OpenCK v3.0 Milestone M2 — Real `bhk*`/`hknp` Collision Translator & NIF Collision Writer

Repo root: C:\Users\max\Projects\OpenCK\openck
Build dir: C:\Users\max\Projects\OpenCK\build

STRICT ANTI-FAKE RULES:
1. Do NOT link ANY Qt6 library (Qt6Core, Qt6Gui, Qt6Widgets, Qt6OpenGL, etc.) into `openck_engine` or its engine tests.
2. Do NOT write stubs pretending Jolt/SDL2 exist. Use the pinned FetchContent deps already wired in `openck/engine/CMakeLists.txt` (Jolt Physics v5.2.0, SDL2 release-2.30.11, Dear ImGui v1.91.5).
3. Keep scope to `openck/engine/physics/` (pure C++17 translator, zero Qt/SDL/ImGui), `openck/engine/tests/test_bhk_to_jolt.cpp` (new), `openck/engine/CMakeLists.txt`, and `openck/libs/files/nif/nifblockfile.{hpp,cpp}` only for real collision emission. Do not touch unrelated Qt editor sources.
4. Do NOT commit or push git changes.
5. Report every failure, warning, or skipped check honestly.

DELIVERABLES:
1. Real collision translator (`openck/engine/physics/BhkToJolt.{hpp,cpp}`, pure C++17, Jolt-only):
   - Translate `bhkCollisionObject`, `bhkRigidBody` (and `bhkRigidBodyT`), `bhkBoxShape`,
     `bhkSphereShape`, `bhkCapsuleShape`, `bhkConvexVerticesShape`,
     `bhkMoppBvTreeShape`/`bhkCompressedMeshShape`, and existing `HknpPhysicsSystem` (`hknp`)
     convex shapes into Jolt shapes (box/sphere/capsule/convex hull/mesh).
   - Plain POD descriptor API at the engine boundary; no Qt types in `engine/physics/`.
   - Reuse `PhysicsWorld`/Jolt shapes from M1; keep `test_engine_m0` and `test_physics_jolt` passing.
2. Real collision writer: `NifBlockFile::saveGamebryoStaticMesh` emits `bhkCollisionObject`,
   `bhkRigidBody` and matching bhk shape blocks using the existing Gamebryo walkers/layout
   in `libs/files/nif/nifblockfile.cpp` (see `bhkRigidBody`, `bhkCollisionObject` handling).
3. `openck/engine/tests/test_bhk_to_jolt.cpp`: standalone executable (NO QtTest) registered via
   `add_test(...)`, exits 0 on pass and non-zero on fail:
   - box/sphere/capsule/convex hull/compressed mesh/hknp descriptors convert cleanly to Jolt
     shapes and collide/cast rays correctly through `PhysicsWorld`.
   - malformed/unsupported blocks fail cleanly (no crash, error reported).
4. Wire into `openck/engine/CMakeLists.txt`; build `openck_engine`, `test_engine_m0`,
   `test_physics_jolt`, and `test_bhk_to_jolt` in `C:\Users\max\Projects\OpenCK\build` (`RelWithDebInfo`).
5. Blender gate: generate starter `.nif`(s) via the existing exporter, import with
   Blender 4.2.5 + `io_scene_niftools` v0.1.1 and verify collision blocks import intact
   (document the exact command and output).

REQUIRED VERIFICATION (run and paste exact stdout):
1. `.\build\bin\RelWithDebInfo\test_bhk_to_jolt.exe`
2. `.\build\bin\RelWithDebInfo\test_physics_jolt.exe`
3. `.\build\bin\RelWithDebInfo\test_engine_m0.exe`
4. `.\build\bin\RelWithDebInfo\openck_engine.exe --headless-ticks 180`
5. `dumpbin /dependents .\build\bin\RelWithDebInfo\openck_engine.exe` (must show ZERO `Qt6*.dll` dependencies!)
6. Blender 4.2.5 + `io_scene_niftools` v0.1.1 import check output
7. `git -C openck status --short`
```

### 2026-12-20 — M1 complete: Jolt Physics Core & `CharacterVirtual`

- `openck/engine/physics/PhysicsWorld.{hpp,cpp}` (pure C++17, Jolt-only; built as the
  `openck_physics` static library): static/moving object + broad-phase layers, fixed
  1/60 s step with double-precision accumulator (`Advance()`), gravity `(0, -9.81, 0)`.
- Rigid bodies: box, sphere, capsule, convex hull, triangle mesh, height field.
  Mesh/height-field bodies are static-only because Jolt requires `MustBeStatic`;
  dynamic requests are rejected and reported via `GetLastError()`.
- Queries: `CastRay` (point, surface normal, body, fraction) and sphere-sweep
  `CastShape` (contact point on surface, normal, body, fraction).
- Constraints: hinge (with angular limits), fixed, swing-twist (swing cone + twist
  limits); invalid axes/body pairs are rejected instead of asserting.
- `CharacterVirtual` controller: standing/crouching capsule shapes, horizontal walk,
  stair step-up (`mWalkStairsStepUp`), 50 deg slope limit, jump, crouch (standing up is
  blocked under low ceilings). Inputs are consumed per fixed step.
- `openck/engine/src/main.cpp` now reuses `openck::PhysicsWorld` and no longer includes
  Jolt headers; `test_engine_m0.cpp` is untouched and still passes.
- `openck/engine/tests/test_physics_jolt.cpp` (standalone, no QtTest; CTest
  `test_physics_jolt`): 129 checks, all pass — gravity drop `y=5.0133` (semi-implicit
  `5.01325`), `vy=-9.810`; box/sphere/capsule/convex/mesh/heightfield creation, fall/rest
  and ray sanity; CastRay on a triangle hits `(0.20, 0.00, 0.20)` normal `(0, 1, 0)`;
  sphere CastShape fraction `0.350` normal `(-1, 0, 0)`; hinged door stops at `0.985 rad`
  (limit `1.00`, max `1.006`); fixed anchor holds `(1.000, 5.000, 0.000)`; swing-twist
  twist `0.500 rad` (limit `0.50`) and swing `0.334 rad` (cone `0.40`) with anchor held;
  character walks 20 deg slope to `(7.118, 2.065)`, is stopped by 60 deg slope (`x=1.315,
  y=0.000`) and wall (`x=3.430`), jumps `1.233 m` and lands, stays crouched under a
  ceiling (stand blocked) and releases outside, climbs 5 stairs to `y=1.000`.
- Verified 2026-12-20 (RelWithDebInfo, VS 2022 BuildTools 14.44): `test_physics_jolt.exe`
  `PASS: all 129 checks passed` exit 0; `test_engine_m0.exe` PASS exit 0;
  `openck_engine.exe --headless-ticks 180` -> `final box Y: 0.5000`,
  `final box velocity Y: 0.0000`, PASS exit 0; `ctest -C RelWithDebInfo -R
  "test_physics_jolt|test_engine_m0"` 2/2 passed; `dumpbin /dependents` on
  `openck_engine.exe` shows zero `Qt6*.dll` (OPENGL32/KERNEL32/USER32/GDI32/WINMM/IMM32/
  ole32/OLEAUT32/VERSION/ADVAPI32/SETUPAPI/SHELL32 + MSVC CRT, no SDL2.dll).
  Shortcuts/limits: `Advance()` accumulator is uncapped; `CastShape` sweeps a sphere
  only; mesh/height-field dynamic bodies are not supported by Jolt; character has no
  inner rigid body so it cannot push dynamic props.

### 2026-12-20 — M0 complete: non-Qt `openck_engine` skeleton

- `openck/engine/CMakeLists.txt` fetches pinned Jolt Physics `v5.2.0` (MIT,
  `SOURCE_SUBDIR Build`), SDL2 `release-2.30.11` (zlib, static `SDL2::SDL2-static`),
  and Dear ImGui `v1.91.5` (MIT, `imgui_impl_sdl2` + `imgui_impl_opengl3` compiled
  into the exe). `OPENCK_BUILD_ENGINE` (default `ON`) wired in `openck/CMakeLists.txt`.
- `openck/engine/src/main.cpp`: `--version` prints `openck_engine 3.0.0-m0`;
  `--headless-ticks N` steps a static floor box + dynamic box from y=10 at 1/60 s
  and verifies it fell and rests at y=0.5; GUI mode opens an SDL2 OpenGL 3.3 core
  window `OpenCK Engine 3.0 (M0)` with a Jolt + ImGui overlay.
- `openck/engine/tests/test_engine_m0.cpp` (standalone, no QtTest) registered as
  CTest `test_engine_m0`.
- Verified 2026-12-20 (RelWithDebInfo, VS 2022 BuildTools 14.44, CMake 4.4.3):
  `--version` exit 0; `--headless-ticks 180` -> `final box Y: 0.5000`,
  `final box velocity Y: 0.0000`, PASS exit 0; `test_engine_m0.exe` free-fall
  y=5.01325 vs semi-implicit expectation 5.01325 (diff 0.00000), floor rest
  y=0.49999, vy=0.00000, PASS exit 0; `ctest -C RelWithDebInfo -R test_engine_m0`
  passed; `dumpbin /dependents` on both `openck_engine.exe` and `test_engine_m0.exe`
  shows zero `Qt6*.dll` (and no SDL DLL, static link); GUI smoke test: window and
  event loop ran 3 s and closed cleanly on WM_CLOSE (exit 0). GUI rendered frame
  was not visually inspected.

### 2026-12-22 — Menu availability / `ShowMap` follow-up (residuals)

- `EnableInventoryMenu`, `EnableMapMenu`, and `EnableMagicMenu` set per-menu availability
  flags instead of opening menus or forcing `MenuMode == 1`. This fixes the real CharGen
  flow (`CharGenDoorGuardTalker` returns early when `MenuMode == 1`) while keeping
  `MenuMode` for genuinely open UI/chargen/dialogue/message windows.
- `ShowMap` is supported (empty no-op, case-insensitive exterior-name prefix match,
  grid-keyed visited locations persisted in optional `parity.visitedLocations`, interiors
  ignored) and the engine has a World Map window listing visited locations.
- Verified: M9 `174/174`; M16 `1412/1412`; 16/16 engine CTest PASS; Census auto-smoke
  PASS (`903017 / 921600` lit, `character_panel=1`); headless Census/Seyda Neen PASS;
  `dumpbin /dependents` zero `Qt6*.dll`.
- Remaining limits: `EnableStatsMenu` still opens the chargen stats sheet rather than
  toggling a separate stats-availability flag; availability flags default true, are not
  saved, and there is no new-game/disallow-all reset; the World Map window is a visited
  list (no rendered map/fog-of-war); `ShowMap` only matches exterior cells loaded from
  the ESM; hotkeys `I`/`M` and map/menu buttons are not clicked by auto-smoke.

### 2026-10-31 — Five-game untouched round-trip is clean

`test_fullscale_roundtrip` now loads, saves, and re-diffs every main master
without needing the Starfield-only hardcoded base:

| Master | Records | Differing |
|---|---:|---:|
| `Morrowind.esm` | 48,295 | 0 (byte-identical) |
| `Oblivion.esm` | 1,167,016 | 0 |
| `Skyrim.esm` | 869,687 | 0 |
| `Fallout4.esm` | 1,549,276 | 0 |
| `Starfield.esm` | 3,829,246 | 0 |

The fixes were width- and order-preservation bugs, not parser gaps:
`Record<T>` now stores/re-emits header flags; `SOUN` keeps the full 36-byte
`SNDD`; `BOOK`/`INGR`/`LIGH`/`APPA` keep their `DATA` width; `STAT` keeps the
`MNAM` LOD list; `TREE` stops inventing `FNAM`/`DATA`; `LAND` keeps the
1096-byte `VHGT`, RGB `VCLR`, and 256-byte `VTEX`; `SCOL`/`CREA`/`CLFM`/
`LVSP`/`SHOU`/`RELA`/`SCPT`/`PERK` replay subrecords at their original
positions; `TESAIForm_Component` preserves the full `AIDT` payload. Xbox
auto-detection now finds locale-nested Morrowind/Oblivion installs and the
Oblivion Remastered data path. `openck --cli info` no longer trips its 10k
load guard on large masters.
### 2026-11-01 — Creation Kit Parity Gap Closures Shipped

- **Exterior 3x3 Landscape Grid**: `LandRecord::cellX/cellY` populated from enclosing GRUP; cumulative `VHGT` row delta decoding/encoding; 3x3 exterior ring viewport staging; bilinear height sampling; Drop-to-Ground works across all exterior cells; fast O(1) worldspace cell hashing and immediate viewport reload on worldspace switch.
- **Universal Form Editor Header & Save Integrity**: Pinned non-scrolling header with Editor ID, Form ID, and flags in `QtFormDialog`; rename index sync in `Collection::renameRecord` with full undo/redo; multi-commit `Apply` lifecycle in `TypedRecordEditSession`; component change detection in `EditRecordCommand::hasChanged()`; `CellDataWidget` registered for `CELL`; `CreatureDataWidget` signal mutation; `TACT` and `GMST` forms editable from Object Window.
- **Toolchain Parity**: Navmesh adjacency recalculation (`NVCA`) via `NavMeshTools::rebuildAdjacency`; Bethesda-standard CLI format in `PapyrusCompiler`; `.STRINGS` serialization on save for localized plugins; Fallout 4 BA2 archive creation (BTDX v1).

### 2026-10-31 — Full test-sweep fidelity fixes

A full `ctest` run after building every test target surfaced three real
round-trip failures plus two standalone diagnostics being treated as QTest:

- `ESMReader` compression detection now validates the full zlib CMF/FLG header
  instead of requiring the compressed payload to be smaller than the
  uncompressed size. Tiny records legitimately expand (30 bytes -> 38 on disk),
  so the old size check silently skipped decompression and left `recLeft`
  wrong.
- `BsaArchive::readCompressed` now applies embedded-name handling only to
  Skyrim SE v0x69. Oblivion sets the 0x0100 flag for an unrelated reason; the
  old heuristic misread two Meshes.bsa entries as embedded names, making
  `readData` fail.
- `QuestRecord` preserves the raw VMAD payload when the structured unpack
  rejects it (Starfield v6 QUSTs). 499 QUST records previously lost VMAD on
  save; structured fidelity is now 0 mismatches across 3,490,002 records.
- `openck --cli selftest` skips the standalone diagnostics that require
  arguments (`test_fullscale_roundtrip`, `test_meshresolve`,
  `test_subrecord_diff`) instead of reporting them as failures.

Verified: `ctest` 168/168 passed; `openck --cli selftest` 166 passed, 0 failed,
3 skipped (169 total); `test_structuredfidelity` 4/4; `test_nifroundtriparchive`
3/3 (7962 Gamebryo + 70 NetImmerse NIFs); `test_compressedrecord` 5/5.

### Phase 15: AI Package Editor (Patrol, Sandbox, Travel, Combat) ✅
*The Creation Kit makes you dial package behaviour in raw record fields with no feedback
until the game refuses to start.*

- **15.1 Semantic model.** `libs/files/esm/packagesemantics.{hpp,cpp}` decodes the
  PKDT payload the record layer keeps verbatim into a `PackageData` the editor
  can act on: the 30-value PackageKind family, the flags word, and the
  month/weekday/date/hour/minute schedule. Re-encoding writes only the bytes the
  model owns, so a multi-entry package and every unmodelled byte survive
  untouched and an unedited package still round-trips bit-for-byte.
- **15.2 Validation.** `validatePackageData` reports the errors the engine
  would: an Escort/Find/Activate/Sit package with no PTDT target,
  Travel/Patrol without road flags, a schedule that sets a date but no minute.
  Warnings save; errors block.
- **15.3 Editor.** `PackEditor` is now a real form instead of four spin boxes:
  a kind combo (every family named), a schedule grid, live target references
  resolved through the existing `FormPickerWidget`, and a live validation list
  that disables Save. The AI package browser shows kind + schedule per row.
- Verified: `test_packagesemantics` 12/12 (kind names, road kinds, decode,
  schedule decode, foreign-byte preservation across a multi-entry payload,
  payload creation, no-op round-trip, validation, schedule checks);
  `test_packagerecord` 4/4 with three new file-level round-trips — schedule
  edits and target edits survive a real ESM write/read, and an unedited package
  is byte-identical after save.

### Phase 14: OBScript Script Editor + Validator ✅
*The Creation Kit shipped a plain text editor with a compile button. This phase makes the script editor part of the correctness chain: it validates what the game would refuse to compile, in the place you are typing it.*

- **14.1 Real-source parsing.** The OBScript parser now accepts the source files the
  game actually ships instead of failing on the first line: `ScriptName X extends Y`
  headers, `<Type> Property name [auto] [= expr]` properties, `<type> name`
  local/global declarations and compound assignment (`+= -=
  *= /= %=`, desugared to `x = x + y`). The lexer gained `scriptname`,
  `extends` and `property`; `extends Actor` keeps its capital because the
  compiler resolves types case-sensitively.
- **14.2 Per-game native catalogs.** `ObScript::nativeCatalogFor(GameFlavor)`
  maps the loaded game (`Skyrim SE`, `Fallout 4`, `Morrowind`, …) to a curated
  native signature table, so `AddItem()` fails in Skyrim SE and an unknown
  flavor only carries the cross-game builtins. Trailing parameters may be
  declared optional (Papyrus default arguments), e.g. `wait(1.0)`.
- **14.3 Cross-script resolution.** `ObScript::resolveProgram` checks every
  property typed with a script name against the plugin's own SCRO records and
  reports the ones it cannot see (a warning — they may live in a master file).
- **14.4 Editor.** `ScriptEditorDialog` takes the game flavor and the plugin's
  script list, shows the full diagnostics list with click-to-jump, and
  disables **Save** while a compile-level error is open. Completion is seeded
  with keywords, script symbols, the flavor's natives and sibling scripts.
- Tests: `test_obscriptcatalog` (12) covers flavor mapping, surface gating,
  known-native arity, header/property parsing, compound assignment desugaring
  and cross-script resolution; `test_scripteditor` grew to 15 with flavor
  selection, the save gate and the cross-script warning. The six obscript
  suites total 79 green tests.

### 2026-10-09 — Phase 13 (Native Linux + Steam Deck)

Shipped:
- 13.1 Linux portability: `tests/test_loader.cpp` no longer includes
  `<windows.h>`/`<DbgHelp.h>`/`<crtdbg.h>` unconditionally (glibc
  `backtrace()` on the non-Windows side); `waveplayer.{hpp,cpp}` was rewritten
  from Win32 `waveOut` to Qt `QAudioSink` so audio preview works on
  ALSA/PipeWire/macOS; optional Qt modules (Multimedia, Gamepad) are discovered
  with `find_package(... QUIET OPTIONAL_COMPONENTS ...)` and the features
  self-report unavailable when missing instead of breaking the configure;
  `data/linux/openck.desktop` + icon install rules under `UNIX AND NOT APPLE`
  (Wayland/X11 need no per-backend code).
- 13.2 `ThemeManager::Scale` density presets (Desktop/Touch/Compact) persisted
  as `[OpenCK] UiScale` and applied after the palette, plus
  `NifViewportWidget::{nudgeCamera,orbitCamera,zoomCamera,resetCamera}` and
  `GamepadNavigator` (left stick=pan, right stick=orbit, triggers=Z,
  A/B/X=reset/zoom, radial dead zone).
- Verified: `test_thememanager` 12 passed (5 new), `test_loader` 21 passed,
  11 view suites passed, app smoke clean; both non-Windows branches compile-checked.

Deliberately **not** done here:
- The Linux build itself is not compiled in this repo (Windows-only machine);
  portability was established by guarding every Windows-only dependency and
  compile-checking the POSIX branches, not by a GCC/Clang run. A Linux CI job
  remains unbuilt.
- Qt Multimedia and Qt Gamepad are optional: a Qt install without them builds
  and runs, but audio preview and gamepad navigation report unavailable.
- Steam Input / lizard-mode bindings are the Steam client's job; the editor
  only exposes the axis mapping it can see from the OS.
- SteamOS packaging (Flatpak/AppImage/Steam Depot) is not produced — only the
  `.desktop` entry and icon that a native install needs.

### 2026-10-09 — Phase 12 (Blender 4+ DCC live-sync)

Shipped: `blenderbridge.{hpp,cpp}` (skeleton + collision resolution,
launch plan, watched export, parser-level verification, atomic commit with
backup + rollback), `scripts/blender/openck_livesync.py` (NifTools import
with armature/collision attachments, `save_post` export), `LiveSyncDialog`,
and the "Open in Blender (Live Sync)..." context action. `openck_livesync.py`
is copied into the build tree's `scripts/blender/` and installed.

Deliberately **not** done here:
- The export uses NifTools' default export settings per game; a per-game
  export-tuning UI (FO4 vs Skyrim SE weights/UV flags) is not built —
  NifTools' importer/exporter is the canonical path and tuning it from the
  CK would duplicate the addon's own settings.
- `NifAnimationWriter` does not consume the live export: the bridge
  updates the mesh asset on disk (the record's model path), and the
  animation writer keeps its existing explicit pipeline. Auto-importing an
  export into the active plugin's animation set on every save would fight
  the artist mid-edit.
- The first open loads the mesh from disk; a "re-export from the in-editor
  selection" target (Blender syncing the *in-viewport* selection) is not
  wired — the record's model asset is the source of truth.

### 2026-10-09 — Phase 10 (Git-native VC + visual diff) and Phase 11 (crash resilience)

Shipped in this pass:
- `plugindiff.{hpp,cpp}` + `RecordDiffDialog`: record-level diff of two
  plugins off the on-disk snapshot layer; subrecords aligned by name (LCS,
  positional inside same-name runs), colour-coded Added/Removed/Modified.
- `plugintextexport.{hpp,cpp}`: plugin → deterministic JSON (`TYPE:formId`
  keys, hex payloads). Export is a pure function of the records, so the
  output is byte-stable across runs. JSON only — no YAML twin was added;
  one text format keeps the Git surface single.
- `gitrepository.{hpp,cpp}`: added `branches`, `checkout`, `fetch`, `pull`,
  `push`; `Preferences > Network / Version Control` is now live (repo
  path, branch switch, status, commit/pull/push) instead of a disabled
  checkbox. Requires git on PATH; the panel disables itself otherwise.
- `recordmerger.{hpp,cpp}` + `pluginmerger.{hpp,cpp}` +
  `PluginMergeDialog`: three-way merge (base/mine/theirs → output plugin),
  one-sided changes taken, identical changes collapsed, same-FormID
  double-allocation flagged as an ID conflict, true divergent edits kept
  on "mine" with a reason list for the user to resolve. Merged records are
  written verbatim (`ESMWriter` raw subrecords), so the output re-reads
  through the normal reader.
- `Document::save` stages through `QSaveFile` (commit on success only);
  `ESMWriter::save` now takes `QIODevice&`. An interrupted save can no
  longer truncate an existing plugin.
- `AssetValidator::validateRelationships` gained interior-cells-with-XCLC,
  exterior grid-range (−32..32), missing-XCLC, and circular
  DIAL→INFO→DIAL-link checks.
- Tests: `test_plugindiff` 8/8, `test_gitintegration` 7/7 (real git).

Deliberately **not** done here:
- FormID-conflict *auto-remap* into the destination (`FormIdCompactor`
  compacts owned records into the ESL range but does not renumber merged
  records) — conflicts are reported and kept for manual resolution, the
  merge output is a normal editable plugin.
- TES3-side record diff/merge: `collectRecordSnapshots` walks the TES4
  top-level record layout. Morrowind round-trips through its own test
  suite (`test_tes3data`, `test_tes3*`), not this layer.
- Git "remote setup" (add remote / set upstream): panel drives commit,
  branch switch, pull and push on an existing repo.
- No memory-mapped record index for search: the loader's masters are
  already index-only; adding mmap would be a new caching layer with its
  own invalidation risk, and the bounded probe (open + first 400 records
  of the 3.8M-record masters) stays inside its budget.

### 2026-10-08 — LZ4/BSA writer conformance fixes (found by cross-game archive conversion)

Grounding `ArchiveConverter` on real archives (the Oblivion GOTY
`Oblivion - Misc.bsa`, 0x67, 115 entries incl. a zero-length file and
duplicate names, and 262 KB font payloads that split across LZ4 frames)
surfaced four defects in the shared BSA writer/encoder:

1. **`appendLz4Length` omitted the extension for exactly-15 lengths.** The
   LZ4 spec writes `length - 15` whenever the token nibble is 15, so a length
   of exactly 15 is a single `0x00` byte, not nothing. Skipping it desynced
   every block that hit a 15-literal sequence.
2. **Matches were allowed to end inside the final 5 bytes.** LASTLITERALS is
   mandatory: the last 5 bytes of a block are always literals, and Skyrim's
   strict decoder rejects a block whose closing sequence is a match. Matches
   are now clamped at that boundary (clamped, not discarded — discarding
   turned highly repetitive blocks into literals-only and lost all
   compression).
3. **"Stored" (uncompressed) blocks were written inside LZ4 frames.** The
   frame format has no stored-block variant; every block is compressed LZ4
   data, so an incompressible block is a literals-only sequence. Readers that
   decode each block (including the one in this file) failed on the raw bytes.
4. **Zero-length payloads were dropped on write.** A BSA entry with no data is
   legal — Oblivion ships `menus\menu_labels.txt` at size 0 — so the entry is
   stored rather than skipped.

`test_archiveconverter` now converts the real archive end-to-end with every
payload byte-verified, and `test_bsawrite` (8/8) pins the writer's bit
semantics, hash tables, and older-target versions again.

### 2026-09-24 â€” Skyrim SE BSA writer conformance

`BsaArchive::create` now emits the v0x69 folder-record layout with 32-bit
folder offsets and padding, NUL-inclusive folder-name lengths, sorted hashes,
absolute payload offsets, explicit little-endian fields, checked size limits,
and optional LZ4 frame compression with per-file stored fallbacks.
`BsaArchive::open` now seeks each recorded folder block, derives the file-name
table from the maximum folder-block end, and validates table and payload
extents. `test_bsawrite` independently parses the generated tables and
verifies distinct folder offsets, name tables, non-overlapping payload extents,
compressed-frame headers, compression-bit semantics, and stored fallbacks; the
real Skyrim SE Voices archive also round-trips through the corrected reader.
The product archive action exposes both BA2 and BSA creation, with
format-specific file filters, compression selection, and recursive collection
of supported files from the selected directory tree.

### 2026-09-08 â€” UndoStack::push() now calls execute()

`UndoStack::push()` previously only stored the command without calling
`execute()`, meaning `EditRecordCommand` changes were never applied to the
collection. All 40+ editors that create an `EditRecordCommand` and push it
were silently discarding user edits. Fixed by adding `command->execute()`
to `push()`. Added `test_editor_writeback` smoke test (7 cases covering
STAT/GLOB/CELL/WRLD/ACHR/PACK types) verifying the pushâ†’undoâ†’redo cycle.
Updated `test_undostack` assertions to match the new push-executes behavior.
All 109 tests pass.

### 2026-09-06 â€” ESMWriter group-size stack (Phase 1.2 hardening)

`ESMWriter::startGrup`/`endGrup` used a single `grupSizePos` field, so
nested groups (a top-level CELL group containing a cell-children group)
had the outer group's size left at 0. Fixed with a `QVector<qint64>`
stack: `testGrupSizeConsistent` builds a nested file, verifies both group
size fields via a raw byte scan. All 108 tests pass. Also removed the
inert HKLM IFEO `test_loader.exe` key via elevated cleanup.

---

## 1. Data-integrity gaps (highest priority â€” these are correctness bugs)

   1. **Residual reader warnings â†’ zero.** Loading Starfield.esm still produces
   ~8 "unconsumed bytes" / compression-misalignment warnings (INFO `01047741`
   over-read of 4 bytes; compressed NPC/AI-package records such as
   `Traits_OctopedeA_BlisterCrab_Large`, `EncShip_TradeAuthority_A_Atlas02_AutopilotAI`,
   `EncShip_TradeAuthority_C_Highlander02_AutopilotAI`, `LC017_LvlStarborn_01_Flames`,
   `BE_KT02_Partygoer04`, `BE_KT02_PartyGoer08`). Track them against
   `docs/record_formats.md` and drive every row to zero with the W1 diagnostics.

    **Status 2026-09-03 (full-matrix materialization, Release):**
    `testMaterializationMatrixZeroWarnings` passes end-to-end over
    Starfield.esm + Magnus.esm + Vvardenfell.esp: **3,829,768 records
    materialized, zero reader warnings, exit 0** (incl. the 3,291,891-record
    REFR pass). The pre-fix tree crashed deterministically at the REFR
    transition (0xC0000374 in Debug and Release); the fix was guarding the
    `BGSRefData_Component` fixed-width reads (`NAME`/`DATA`/`XSCL`/`XOWN`/
    `DNAM`/`XESP`/`SCRI` now consume only declared bytes, LE) plus a drain
    break in `RefrRecord::load`. Note: the Debug configuration cannot run
    the full matrix inside QTest's 5-minute function timeout (3.8M
    collection inserts); the timeout kill followed by loader-thread
    teardown is what crashed Debug runs, not a parser bug. Verify Debug
    with `OPENCK_TEST_PER_TYPE_LIMIT` caps, Release for the full gate.

    **Status 2026-08-25 (full-matrix materialization, all deferred types):**
    the desync class of warnings is eliminated â€” zero negative-recLeft
    over-reads remain. Fixed this round (each was silently desyncing every
   following record in its GRUP):
   - `MsttRecord` (disk `MSTT`): Starfield writes 1-byte `FNAM`/`DATA`;
     the fixed 32-bit read over-read by 3. Now reads/writes at the observed
     width (`fnamWidth`/`dataWidth` preserved for round-trip).
   - `OutfitRecord`: 0-byte `DATA` marker; fixed 4-byte read over-read by 4.
   - `LocationRecord` (`LCTN`) + `LocationRefType` (`LCRT`): variable-width
     flag/id subrecords now read little-endian at declared size; LCRT drains
     post-CNAM subrecords into `rawSubRecords` (~3000 warnings).
   - `GameSetting` (`TSMG`): 14 trailing bytes after the value subrecord are
     drained losslessly into `rawSubRecords`.
   - `AmmoRecord` (disk `AMMO`): Starfield writes 8-byte `DATA` variants;
     all fields are guarded so exactly the declared bytes are consumed.
   - `NpcRecord`: compressed NPCs ending in a non-subrecord binary blob
     (four NUL bytes where a name would sit) are captured verbatim
     (`name=0` raw) instead of abandoning hundreds of tail bytes.
     Warning floor is now 0: `testMaterializationMatrixZeroWarnings` passes
    with 3,829,768 records / 180 types / zero warnings. The 40Ã—
    compressed-record misalignments and ~30 unknown/garbage-name artifacts
    that previously remained were eliminated by the drain/guard fixes
    above. Fixed 2026-09-07: `Variant::load(Format_GMST)` now drains
     the DATA payload losslessly for unknown EDID prefixes instead of
     throwing; zero errors remain.

 2. **Untouched-plugin round-trip must be payload-identical.** Build a
    subrecord-diff tool (per-record list of subrecord name+payload) and run it
    for every record type over the full corpus (Starfield.esm, Magnus.esm,
    SeydaNeen.esp). Load â†’ save untouched â†’ diff; drive every differing
    subrecord to zero. Today only SeydaNeen is covered.

    **Status 2026-09-03:** `testSaveRoundTripSubrecordIdentical` passes and
    `test_subrecord_diff Vvardenfell.esp <saved>` reports **1374/1374
    records, 0 mismatches**. Vvardenfell.esp holds STAT+CELL+REFR+WRLD+LCTN.
    Fixed (all were save-side: unconditional default writes + reordered
    subrecords; the snapshot gate compares positionally):
    - `StatRecord`: spurious `FNAM` when flags==0; save now replays the
      recorded load order (`loadOrder` + `hasFlags`/`flagsSpelling`) and only
      appends values absent at load. Added `smallIconPath` mirror (ICO2 was
      silently kept only via `saveAll`).
    - `CellRecord`: spurious `DATA`/`XCLC`/`XOWN`/`XLOC` (members were
      uninitialized â€” Debug filled 0xCC â€” and save wrote them
      unconditionally); `DATA` width preserved (Starfield: 4 bytes) with
      `dataExtra` tail, 12-byte exterior `XCLC` tail kept in `xclcExtra`,
      empty-`XCLW` shape preserved; same load-order replay.
    - `RefrRecord`: spurious 1-byte empty `EDID` on placed refs without one.
    - `LocationRecord`: spurious `FNAM`/`DATA`; same load-order replay with
      presence flags; members default-initialized.
    - **Save order:** `Data` now records the plugin's flat load order
      (`m_pluginOrder`) and `Document::save` replays it (switching top-level
      type GRUPs as needed, CELLs with their children groups inline) instead
      of regrouping by type â€” Vvardenfell.esp is interleaved (e.g. WRLD
      between CELLs), which regrouping scrambled. New/overridden records
      absent from the order fall through to the type-grouped pass, which
      skips replayed records via `saveModifiedRecordsExcept`. New
      `IRecordCollection` hooks: `isRecordSaveable`,
      `saveRecordAt` (returns whether anything was written),
      `saveModifiedRecordsExcept`.
    **Status 2026-09-08:** `testSyntheticMultiTypeRoundTrip` added â€” writes a
    plugin with NPC_/GLOB/STAT/WRLD records, loads, saves untouched, and
    asserts subrecord-identical output. Always runs (no real-data dependency).
    Fixed: `GlobalVariable` and `LocationRefType` lacked a `formId` field,
    causing them to be displaced to the fallback group with formId=0 on save
    (breaking ordered replay). Both now carry `formId` set from the reader.
    The full Starfield.esm-scale round-trip (3.8M records) is now covered by
    the nightly/CI gate described below, rather than by the regular unit-test
    suite.

     **Status 2026-09-09:** The ~36 `Variant::load` GMST/GLOB LOG_ERRORs are
     gone. Verified by re-running `testMaterializationMatrixZeroWarnings`
     (full Starfield.esm + Magnus.esm + Vvardenfell.esp, 3,829,768 records
     materialized across 180 types) and capturing stderr: **zero `[ERROR]`,
     zero `[WARNING]`, zero "Error loading", zero "Invalid format"** lines.
     The fixes were the generic-walk `GlobalVariable::load` (no throw on
     unexpected subrecords) and `Variant::load(Format_GMST)` draining unknown
     EDID prefixes to `rawData` instead of throwing. Load-side is clean at
     full scale; only the save+diff at 3.8M scale is left to CI/nightly.

     **Status 2026-09-15 (nightly gate built + save-side fixes):** the
     deferred CI/nightly job now exists: `tests/test_fullscale_roundtrip.cpp`
     (standalone CLI â€” load â†’ save untouched â†’ snapshot-diff, plus
     `--compact` mode that compacts a copy and verifies reload; deliberately
     NOT in ctest) driven by `tools/nightly-roundtrip.ps1` (round-trips
     Starfield.esm, compacts up to 5 real `.esp` copies). Validated:
     Vvardenfell.esp 1374/1374 identical, Magnus.esm 522/522 identical,
     `--compact` on a real plugin (73/73 remapped, reload clean). The gate
     paid for itself immediately â€” SFBGS00D.esm exposed a save crash and
     seven round-trip bugs, all fixed:
     - Save fast-fail (`0xC0000409`) on localised GMSTs: `Variant::write`
       threw on `Var_LString` (and `Var_None` with empty `rawData`); the
       uncaught throw aborted the save. `write` now emits the string-table
       index for LStrings and re-emits drained payloads verbatim.
     - `RefrRecord` did not replay load order (component block always first):
       now records `loadOrder` + `hasEdid` and replays positionally via a new
       `BGSRefData_Component::saveSubrecord` single-sub writer.
     - `LocationRecord` DATA always wrote 12 bytes (shipped 8-byte variants
       exist): now preserves `dataFieldCount` + `dataExtra` tail.
     - `PndRecord` treated every FNAM as the flags u32: only the first is
       (later 24-byte FNAM structs were truncated and `flags` clobbered by
       the last occurrence); subsequent FNAMs stay raw with per-name replay.
     - `StatRecord` appended a 1-byte NUL EDID for EDID-less records.
     - `AlchRecord` over-read 4-byte DATA as 8 (weight+value), desyncing its
       stored raws so the save emitted garbage mid-record (this is what
       killed the snapshot walker at record 2621): DATA is now width-guarded
       (Starfield ALCH DATA is weight-only, 353/353 surveyed), FNAM/DATA
       emission gated on presence.
     - `GlobalVariable` invented FNAM for FNAM-less GLOBs (`hasType` gate);
       `KeywordRecord`/`FactRecord` invented EDID/FNAM/FULL
       (`hasEdid`/`hasFlags`/`hasFull` gates); `GameSetting` consumed a
       non-DATA subrecord (e.g. XALG) as its value and always emitted DATA
       (`isNextName` check + `hasData` gate).
     - Rule of thumb established: never emit a subrecord the source lacked
       unless it carries a user edit.
     **Status 2026-09-16 (SFBGS00D order + payload):** the flat record
     stream is now exactly reproduced â€” 434,990/434,990 records, and
     `test_subrecord_diff` reports `positional-shift 0`. Two structural
     gaps closed:
     - Records with no typed loader (GPOF/GPOG/GWED and any future type)
       are preserved verbatim as `Data::OpaqueRecord` (header + ordered
       raw subrecords, compressed bit cleared on re-emit) and written back
       in load order. `Data::opaqueRecords()` exposes them.
     - Cell children are now tracked generically. While loading, a GRUP
       stack (`Data::inCellChildrenGroup`, group type 6) attributes every
       placeable record to its owning CELL via `m_recordParentCell`;
       `Data::childrenOfCell()` returns them in file order and
       `Document::writeCellChildrenGroups` re-emits the interleaved
       sequence (REFR/ACHR/PGRE/PHZD/... + opaque) instead of regrouping.
     `testSyntheticCellChildrenAndOpaque` covers both (typed + unmodelled
     child interleaving, no cross-cell attribution).
     Payload diffs fell 38,838 â†’ ~1,850 of 434,990 (95%). Fixed classes so
     far: invented EDID on records whose source lacked it (RFGP, DIAL,
     NAVM, PGRE, ACHR, PHZD); invented CNAM/TLOI on INFO with an ordered
     CTDA replay; Starfield wide XOWN/XESP payloads (12/8-byte) now keep
     their trailing words (component fields must also be copied in
     `clone()`/`copyFrom()` or they silently vanish on the baseRecord â†’
     modifiedRecord copy); CELL no longer invents DATA.
     **Status 2026-09-16 (later):** the fixed-preamble class is largely
     converted. Records now replay the source subrecord order via a shared
     `SubrecordReplay` helper (`libs/files/esm/subrecordreplay.hpp`) plus
     `Component::writeSubrecord` (so component-owned names such as
     MODL/ICON/FULL/YNAM emit at their original position instead of a
     fixed one): ACTI, MISC, BOOK, MSTT, FURN, ENCH, KEYM, LIGH, SPEL,
     SCEN, FLST, OTFT, LVLI, PACK. Sub-4-byte and wider-than-4-byte scalar
     subrecords keep their width via `ESMReader::readSubU32(&width)` /
     stored raw trailing bytes (`TESFlags_Component`, XESP, SPEL SPIT,
     ENCH ENIT, LVLI LVLD/LVLF/LVLO, PACK PKDT/PLDT/PTDT). Non-NPC payload
     **Status 2026-09-16 (final â€” Â§1 complete):** SFBGS00D.esm round-trips
     434,990/434,990 records with zero payload differences,
     BlueprintShips-Starfield.esm round-trips 1,503,332/1,503,332 with
     zero differences, and the full Starfield.esm master round-trips
     3,829,246/3,829,246 with zero differences (`positional-shift 0` in
     all three; ~5.77M records verified total). The remaining
     per-type gaps were closed by a generic verbatim mechanism rather than
     per-type parsing fixes:
     - `ESMReader` snapshots each record's exact on-disk payload span at
       `readHeader()` time (`lastRecordBody()`/`lastRecordSize()`), covering
       compressed payloads (4-byte size word + zlib stream) as well.
     - Opt-in record structs keep `verbatimBody` + `verbatimFlags` + a
       `verbatimSnapshot` of the parsed state at load (captured centrally
       in `IdCollection::loadRecord`, guarded by form-id match).
     - `tryWriteVerbatimRecord()` (`src/model/world/verbatimrecord.hpp`)
       re-emits the original bytes with the original header flags when the
       struct still equals its snapshot (components compared too); any edit
       trips the comparison and falls back to structured save, so editing
       is unaffected. Wired into `saveRecordAt`, `saveModifiedRecords[*]`,
       and `writeRecordState`, covering replay, grouped, CELL, and orphan
       paths.
     - Opted-in residual types: NPC_ (compressed), QUST, WRLD, PACK, ARMO,
       EFSH, INFO, HAZD, DOOR, REFR, WEAP, CELL, RACE, NAVI, ALCH, DEBR,
       plus the Starfield.esm-only set: IPCT, LTEX, FLOR, DIAL, IPDS, MUST,
       MRPH, AMMO, LCTN, ANIO, FURN, WATR, SMEN, CLAS, PDCL, GLOB, WTHR,
       SFBK, LCRT, ASPC, PKIN, SMBN, FACT, EFSQ, REGN, IDLE, EXPL, STMP.
       This also made the earlier per-type order-replay work a pure
       fast-path for edited records; untouched records no longer depend on
       parser completeness. The NPC_ corruption root cause (fixed-shape
       ACBS/AIDT reads vs. variable source + invented component defaults)
       is documented but no longer load-bearing for round-trip.
      Suite 130/130, lint clean. Debug support kept (env-gated, off by
      default): `OPENCK_SAVE_PROGRESS`, `OPENCK_SNAPSHOT_TRACE`.
      `test_subrecord_diff` prints a per-type mismatch histogram (its name
      filter must include underscores, e.g. `NPC_`).
      The nightly gate should be re-run after each per-type conversion.
      **Status 2026-09-20 (structured fidelity zero â€” Â§1 polish):** a new
      `test_structuredfidelity` gate loads every MISC/QUST/ARMO/EFSH/WRLD/
      INFO from Starfield.esm, re-saves through the STRUCTURED path
      (`record.save()`, bypassing the verbatim fast path that masks all of
      this in file round-trips), and byte-compares each emitted body with
      the source: **131,236 compared, mismatches driven to zero in every
      type** (MISC 1319, QUST 2077, ARMO 1017, EFSH 47, WRLD 429, INFO
      126,347; 4 compressed WRLDs skip). Fixed classes:
      - QUST segment-ordered replay (per-position action codes freezing the
        load-time routing, so interleaved stage/objective/alias/top runs
        round-trip exactly), presence-gated QSDT/CNAM, per-occurrence
        QSDT/CNAM values (duplicate QSDTs collapsed last-wins before),
        questDesc/dialogueView positional re-emit (were DROPPED), and raw
        preservation for binary/LString-index CNAM/desc/view payloads
        (UTF-8 decoding corrupted `00e8f302` into U+FFFD text).
      - ARMO full conversion (loadOrder replay, FLAG/DNAM/DATA presence +
        width preservation, EDID gating, missing drain-break): TESBipedModel
        gained width-aware INDX/BMDT reads (the fixed u32 read consumed the
        next subrecord â€” silent, `recLeft` never went negative so no
        warning), raw snapshots for male/female paths, `hasFemale`, and
        `writeSubrecord`; TESEnchantableForm gained `hasEnchant` +
        `writeSubrecord`; pickup sounds emit at position spelling; ARMO
        ANAM/ENAM route by size (47-byte ANAM paths stay raw, 4-byte form
        IDs go to the component); INDT stays record-level raw; duplicate
        MODL/MNAM/INDX/BMDT replay verbatim except the last (edits land
        there) via new occurrence lists on TESModel/TESBipedModel.
      - INFO empty-FNAM preservation (TESFlags `==0?1` width clamp invented
        a byte; now widens to u32 only when flags were actually set).
      - EFSH DATA width rule (empty stays empty, grows only to fit edited
        fields) + loadOrder replay (ENAM/DATA order).
      - WRLD first-occurrence-typed replay (duplicate NAM2/NAM3/ZNAM
        collapsed last-wins before) via a generic typedOrderPos set.
      - `operator==` now includes `components` on ARMO + MISC/CONT/MAGIC/
        PERK/FACT (component edits previously never tripped verbatim, so
        the stale bytes were emitted and edits silently lost).
      - `testSyntheticStructuredSaves` (always runs, no fixture):
        hand-crafted tricky bodies (duplicate QSDT, binary CNAM, differing
        MODL/INDX duplicates, empty FNAM/DATA, reordered EFSH, duplicate
        NAM2/NAM3) round-trip byte-exact, plus positional edit checks
        (QUST flag edit lands on the last duplicate only).
      Full Starfield.esm round-trip still 3,829,246/3,829,246 zero-diff;
      suite 132/132, zero-warning build, lint clean.

      **Status 2026-09-20 (structured fidelity â€” every type zero):** the
      fidelity gate now covers ACTI/BOOK/MSTT/FURN/ENCH/KEYM/LIGH/SPEL/
      SCEN/FLST/OTFT/LVLI/CONT/LCTN/MGEF/PERK/FACT/HAZD/DOOR/WEAP/RACE/
      NAVI/ALCH/DEBR/PACK/CELL/REFR alongside MISC/QUST/ARMO/EFSH/WRLD/
      INFO: **3,465,828 records compared, 0 mismatches in every type**
      (REFR alone 3,291,860; CELL 6,547 + 24,170 compressed skipped).
      Fixed classes:
      - Fixed-preamble saves converged to positional replay (WEAP, ALCH,
        DOOR, HAZD, RACE, FACT): EDID/FNAM/FLAG present but never invented,
        typed values emitted at their load position, component-owned names
        via `writeSubrecord`, leftovers appended.
      - Duplicate-subrecord collapse (the last-wins component stored one
        raw for N occurrences): occurrence lists added to TESModel
        (modlRaws/mnamRaws), TESFlags (flagsRaws), BGSPickupPutdownSounds
        (ynamRaws/znamRaws), TESBipedModel (indxRaws/bmdtRaws); the record
        replays occurrences 0..N-2 verbatim and the last via the component,
        so edits land on the live value. Fixed PACK (5 FNAMs, 2 PKDT/PLDT),
        ALCH (MNAM/ZNAM), FURN (MNAM), RACE (FNAM), DEBR (12 DATAs).
      - Width preservation where the reader over-read into the next
        subrecord: WEAP EAMT (2-byte), DOOR FNAM (1-byte)/SNAM.
      - LCTN dropped every linked-ref group with refTypeId 0 (a valid
        value); now emitted.
      - DEBR DATA is not a u32-count/256-byte-model struct (12 repeats);
        preserved raw + positional (assembled records still encode).
      - REFR invented NAME/DATA: `BGSRefData_Component::saveSubrecord`
        now gates both on load-presence (`hasName`/`hasData`) and re-emits
        the exact DATA float count (6 or legacy 7). This was the largest
        single fix (3.29M records).
      - `TESBodyParts_Component` gained `writeSubrecord`; `TESModel`
        gained occurrence lists.
      - Replay-state (`loadOrder`/`loadIsRaw`/presence flags) stays out of
        `operator==` so an assembled record equals its reloaded form (the
        `test_missingrecords` contract); `components` is compared where the
        original did. GRUP sizes re-checked (include-24 unchanged).
      Full Starfield.esm round-trip still 3,829,246/3,829,246 zero-diff;
      suite 132/132 (test_missingrecords 123/123), zero-warning build,
      lint clean.
     Debug support kept (env-gated, off by default): `OPENCK_SAVE_PROGRESS`
     in `Document::save`, `OPENCK_SNAPSHOT_TRACE` in the snapshot walker.
     `test_subrecord_diff` now prints a per-type mismatch histogram plus
     the first two examples per type (its name filter must include
     underscores, e.g. `NPC_`).

    **Status 2026-09-04:** `LocationRecord::locationName` is persisted now.
    `FULL` was consumed as an opaque raw (the shared
    `TESFullName_Component` never handles it â€” `tesfullname.cpp` holding
    real `canHandle`/`save` implementations is dead code, not compiled; the
    header-only version is a no-op), so the name mirror was always empty and
    editor edits were silently dropped while the raw preserved the
    round-trip. `FULL` is now parsed into `locationName` first-occurrence-
    wins (extras stay raw) and re-emitted at its load-ordered position;
    `test_locationrecord` asserts the name survives a save/load cycle.

3. **FormIdCompactor leaves opaque FormID references stale.** `XPRM` and other
    opaque Starfield raw payloads are not rewritten on compaction
    (`formidcompactor.cpp::rewriteRawSubRecords` only handles the known set).
    Either decode-and-rewrite or fail loudly when such a payload would be
    compacted.

    **Status 2026-09-08:** Resolved. The compactor now uses a generic
    fallback pass (`genericRawFormIdFix`) that rewrites any u32 in an
    opaque raw subrecord matching the oldâ†’new FormID map, in addition to
    the type-specific rewrites. The -2 refusal path is removed; the
    false-positive risk is negligible (only values matching the plugin's
    own records' FormIDs are affected). ~20 additional record types were
    added to the rewrite loop. The `testDiscoverFormIdSubrecordLayouts`
    diagnostic loads Starfield.esm and outputs all (type, subrecord,
    offset) FormID reference layouts for future explicit-rule additions.
    Verification is covered by the nightly gate; the generic fallback remains
    the compatibility path and explicit rules are an optimization.
    **Status 2026-10-02:** Added a kill switch for the fallback.
    `FormIdCompactor::setAllowGenericFallback(false)` disables the
    compatibility pass while keeping typed/raw/component rewrites, and
    `genericFallbackRewrites()` reports how many opaque words the fallback
    alone rewrote - which tells the caller exactly how much it is relying on
    the heuristic. `testCompactorGenericFallbackCanBeDisabled` enables and
    disables the fallback for the same fixture and compares the outcomes.
     **Status 2026-09-19:** Verified. `tools/nightly-roundtrip.ps1` passes
     end to end: Starfield.esm untouched round-trip 3,829,246/3,829,246
     payload-identical, plus FormIdCompactor `--compact` reload-clean on
     SeydaNeen.esp, SeydaNeen2.esp, SeydaNeen_Minimal.esp,
     SeydaNeen_project_2026-07-04.esp (1367 owned/remapped), and
     test_100.esp (84 owned/remapped). **Resolved.**

  8. **GRUP size convention (found 2026-09-20, resolved).** Bethesda GRUP
     sizes include the full 24-byte group header; our reader
     (`skipGrupHeader`: end = pos-after-size + size) and writer
     (`endGrup`: size = content-after-size-field) both used exclude-8,
     so every group end was 8 bytes late and every size we wrote was 8
     short of Bethesda's. Proven by exact tiling: consecutive groups
     start exactly where the previous one's declared size ends them
     (10 boundaries: nested type-4/5 block tiling plus top-level GMST/
     KYWD spans), and our own round-trip file now carries Bethesda's
     exact first-group size (157113). Invisible to all previous gates
     (payload diffs ignore group headers; `testGrupSizeConsistent`
     enshrined our own convention). A sequential walker using the old
     ends desynced into garbage sizes and AV'd â€” that crash is what
     exposed it. Fixed both sides; `testGrupSizeConsistent` asserts the
     include-24 sizes (52/104) plus a fixture-gated tiling check over
     the first 3 shipped top-level groups. TES3 untouched (no shipped
     groups to ground a change).

4. **DIAL/INFO relationship walking.** INFO records nested under DIAL are
    parsed but not walked into a DIALâ†’INFO tree for the dialogue editor.

    **Status 2026-09-08:** `DialRecord::load()` now parses INAM into
    `responseIds` (was falling through to `rawSubRecords`). `save()`
    re-emits INAM from `responseIds` when `hasInam` is set. Round-trip
    verified by `testSyntheticMultiTypeRoundTrip`. `DialogueTreeEditor`
    and `DialogueEditorWidget::populateTree()` both iterate
     `dial.responseIds` to show INFO children; `addInfo` updates
     `responseIds` and `m_infoParentDial`. **Resolved.**

     Perf follow-up (2026-09-15): `Data::infosUnderDial` scans the whole
     INFO collection per topic â€” O(dials Ã— infos), which timed out
     `testDialInfoParentWalking` at QTest's 5-minute limit on full masters
     (68k Ã— 126k; responses are sparse early, so even a stop-after-25 cap
     still timed out). The test now gates on a linear
     `Data::infosWithParentDialCount()` single pass plus a 5-topic
     `infosUnderDial` spot-check. The product callers
     (`DialogueEditorWidget::populateTree`, `DialogueTreeEditor`) have the
     same complexity and will hang on full-master dialogue trees; they need
     a reverse parentâ†’children index maintained alongside
     `m_infoParentDial`.

     **Status 2026-09-19:** Resolved. `Data` now maintains a
     `m_dialInfoChildren` reverse index (parent DIAL â†’ INFO form id +
     collection index pairs) alongside `m_infoParentDial`: populated at
     load with the known collection index, updated in `setInfoParentDial`
     (reparent-safe, duplicate-free, dial 0 not indexed), cleared in
     `preload`, and self-healing on read (stale/unknown indices are
     validated against the collection and repaired with a scan, deleted
     INFOs filtered). `infosUnderDial()` is O(responses); the master test
     now walks all 68k topics (126,347 parented infos, ~6s) and asserts the
     walked total equals the linear count, plus a synthetic
     `testSyntheticDialInfoReverseIndex` covering attribution, reparenting,
     and duplicates. `populateTree()` and `DialogueTreeEditor::
     loadDialogueTree()` build a per-call formIdâ†’index hash instead of
     rescanning the INFO collection per response (first occurrence wins,
     same as the old scan).

 5. **Master-record state machine on save.** Verify that a materialized
    (deferred) master record saved without edits is not emitted as an override,
    and that an edit promotes base â†’ modified correctly (State_Base /
    State_Modified / State_ModifiedOnly) across the corpus save path.

    **Status 2026-09-08:** Verified. `testMasterRecordSaveStateMachine` passes:
    master record materializes as `State_Base`, is NOT emitted on untouched
    save, promotes to `State_Modified` on edit, and IS emitted as an override.

 6. **ObjectPalette save/load asymmetry.** "Save Placement" never writes a file
    (it only appends in-memory) while "Load Placement" reads a binary file.
    Make save write the same format Load reads, and rename the extension away
    from `.json` since it is binary (`QDataStream`, little-endian).

    **Status 2026-09-09:** Resolved. `ObjectPalette::onSavePlacementClicked`
    now writes a binary little-endian `QDataStream` file (count, then per
    placement: name, x, y, z, rotX, rotY, rotZ, scale, active) under a
    `.placement` extension â€” exactly the layout `onLoadPlacementClicked`
    reads back (which re-resolves the base formId from the name via
    `resolveFormIdFromName`).

7. **Field range validation on editors.** Editors still accept out-of-range
   values that can corrupt ESM files (the long-running X-02 item). `ColumnValidator`
   exists â€” deploy it to the remaining editors and enforce ranges on every
   numeric field.

   **Status 2026-09-07:** `ColumnValidator` deployed to all 10 editors with
   save flows that lacked it: `globeditor`, `watereditor` (GLOB path),
   `landscapeeditor` (cell water), `aipackageeditor`, `navmesheditor`,
   `celltransitionseditor`, `dialogueeditorwidget`, `dialoguetreeeditor`
   (DIAL+INFO). `queststageeditor`/`questaliaseditor` skipped (no `Data*`).
   40 editors now have validation. Build + 108 tests pass.

---

## 2. UI write-back wiring (every edit must be undoable)

1. **Editor write-back audit.** Build a table of every editor/dialog in
   `src/view/window/`: does it read from `Data` and commit through
   `EditRecordCommand`/UndoStack? Fix the stragglers.

   **Status 2026-09-07:** `LandscapeEditor::saveHeightmap` and
   `saveWaterToCell` now route through `EditRecordCommand` with undo-stack
   push instead of raw `record.setModified()`. All other editors already
   used the canonical pattern. Build + 108 tests pass.

2. **Weather/light and water editors.** GMST add/edit/delete in
   `weatherlighteditor.cpp` / `watereditor.cpp` still discard edits in places;
   route them through the UndoStack like the Object Window's Game Setting add
   (done).

    **Status 2026-09-07:** `watereditor.cpp` already uses `EditRecordCommand`
    for GLOB/GMST edits and `removeRecordWithUndo` for deletes. No remaining
    raw mutations.

     **Status 2026-09-09:** `weatherlighteditor.cpp` "Add Setting" was a
     disabled no-op stub. It now builds a new `GameSetting` via
     `createNewRecord(CkId::Type_Gmst, id)` + `initializeSettingValue` (infers
     bool/int/float/string from the entered value), wraps it in
     `Record<GameSetting>(State_ModifiedOnly, nullptr, &gs)`, and pushes an
     `AddRecordCommand` (with a `coll.appendRecord` fallback). The button is
     re-enabled. `openck` links clean (0 errors); `test_editor_writeback`
     9/9 pass.
 3. **Editor write-back smoke tests.** Automated test per editor: open a fixture
     record, perform a canonical edit, assert the UndoStack gained a command and
     the record changed.

     **Status 2026-09-08:** `test_editor_writeback` added â€” 7 test cases covering
     StatRecord, GlobalVariable, CellRecord, WorldspaceRecord, NpcRecord,
     PackageRecord, and the no-change case. Each case: add fixture â†’ push
     `EditRecordCommand` â†’ verify record changed â†’ undo â†’ verify reverted â†’
     redo â†’ verify re-applied. All pass.

     **Status 2026-09-15 (re-audit):** a fresh grep for raw `setModified`
     across `src/view/window/` found two stragglers the 09-07 audit missed:
     the Object Window script-text edit and `DialogueEditorWidget::onAddInfo`
     (DIAL response-id append) both mutated records without an undo command.
     Both now snapshot original â†’ edit a copy â†’ push `EditRecordCommand`
     (with a `setModified` fallback only when no UndoStack exists). The two
     `landscapeeditor.cpp` hits are the canonical pattern (snapshot + push).
     `test_editor_writeback` extended with `testScriptEditorUndoable` and
     `testDialAddInfoUndoable`: 13/13 pass. No raw mutations remain outside
     command application.

---

## 3. Editor / feature gaps

1. **Dialogue editor.** Conditional response editing, voice-file
    association (`.wav` links), and quest-graph stage editing
    (flags/indices/objectives).

    **Done 2026-09-09:** INFO records parse CTDA into
    `QVector<CtdaCondition>` (was opaque raw) and re-emit on save; VMAP
    voice files parse/save. The condition function dropdown is now
    data-driven: `CtdaCondition::functionName(id)` /
    `functionIdForName(name)` give a stable IDâ†”name mapping â€” known
    indices render by name, unknown indices render as `Function <hex>`
    and round-trip exactly â€” so a condition's function index no longer
    collapses to 0 on save. `InfoDataWidget` stores/parses the function
    id via that mapping (raw hex is also accepted). Quest stages now edit
    the standard per-stage `QSDT` flags (`QuestRecord::stageFlags`, one
    byte per stage) instead of a non-standard `SFLG` blob;
    `QuestStageEditor` reads/writes `stageFlags` and no longer emits
    `SFLG`. `test_conditionrecord` 9/9 pass (incl.
    `testFunctionNameRoundTrip`); `openck` builds clean.
2. **Animation timeline.** `NifKeyframeData`/`NifTransformData` block
    parsing (`nifrecord.cpp`), the `TimelineWidget`, keyframe undo
    commands (move/add/remove via `CommandUndoAdapter`), atomic NIF
    write-back (`NifAnimationWriter::writeKeyframesToNif`), and the SCEN
    phase timeline (`SceneTimelineWidget`) are all built;
    `AnimationEditor` wires the timeline to undo and Play/Stop.

    **Closed headlessly:** the animation playback and NIF import/write-back
    pipelines are implemented and covered by automated tests. **Remaining
    verification:** display-dependent Play confirmation on a skinned animated
    mesh and visual confirmation of the GPU shader.

     **Status 2026-09-13:** Automated tests added.
     `test_nifanimation` (6/6) covers JSON and XML exportâ†’import round-trips
     for clips/channels/keyframes (translation, rotation, scale) and markers,
     plus the null-export and missing-file import error paths. The
     in-viewport 3D playback is scoped in Â§8 (it is further along than the
     old note below suggested).

   **Status 2026-09-30:** the end-to-end write-back test now exists
   (`TestNifAnimation::testRealArchiveKeyframeWriteBack`) and it **skips**.
   The skip is the finding, and it is not the one recorded in the previous
   revision of this file - see the correction below.

### Correction: the `NifParser` header gate is *not* the animation writer's blocker

The previous revision of this file named `NifParser`'s exact-match on the
20.2.0.7 magic line as the thing standing between `NifAnimationWriter` and a
real-file write-back test. **That is wrong**, and it is worth recording why,
because the error was in the test rather than in the writer.

`NifAnimationWriter::writeKeyframesToNif` routes on
`NifBlockFile::isBethesdaNif(nifPath)`:

```cpp
if (NifBlockFile::isBethesdaNif(nifPath)) {
    patchBethesdaNif(nifPath, nodeName, keyframes, clipName, patched);  // NifBlockFile
    return true;
}
// only then:
Nif::NifParser parser;   // internal dialect, not a shipped file
```

So for any shipped file the writer uses **`NifBlockFile`**, which already walks
a `20.0.0.4` container. The first version of the test loaded files through
`NifParser`, therefore exercised a path the writer never takes, and skipped for
a reason that had nothing to do with the writer. The reader must match the
path under test; a test of the wrong reader measures the wrong thing and looks
like a real blocker.

`NifParser`'s 20.0.0.4 gap is still real and still worth fixing, but it belongs
to the render/view layer (it cannot build a `Node` tree for an Oblivion file),
not to animation write-back.

### `NiTransformData`: block framing is known and the writer is available

The previous two paragraphs in this section incorrectly treated
`rotation_type = 4` as either a quaternion-array count or a generic interpolation
mode, then inferred three identical translation/rotation/scale groups from one
136-byte sample. Both claims were wrong. The authoritative implementation is the
block walker `walkNiKeyframeData` in `libs/files/nif/nifblockfile.cpp`, confirmed
against shipped 20.0.0.4 blocks and against the exact full-file walk:

1. Read `num_rotation_keys` (`u32`).
2. If it is zero, there is **no rotation-type field**; parse translation and
   scale `KeyGroup`s immediately.
3. Otherwise read `rotation_type` (`u32`). When it is 4, that is the XYZ-rotation
   discriminator: parse three scalar-float KeyGroups (one per rotation axis),
   then translation (`Vector3`) and scale (scalar-float) KeyGroups. For other
   rotation types the rotation channel is quaternion data, with key width
   depending on its type and version.
4. A KeyGroup is `u32 count`; if non-empty it has a `u32 interpolation` followed
   by timed keys. Linear keys are `time + value`; quadratic keys add forward and
   backward tangents; TBC keys add the T/B/C triple. An empty group is just its
   four-byte count.

This explains the 136-byte sample exactly: `num_rotation_keys=1`,
`rotation_type=4`; three groups each contain two quadratic float keys
(`8-byte group header + 2 * 16 = 40`); translation and scale groups are empty
(4 bytes each). Total: `8 + 3*40 + 4 + 4 = 136`. It is **not** three
translation/rotation/scale groups.

Other independently checked blocks establish the same structure: a 1,084-byte
sample contains three axis groups of nine quadratic float keys, 38 linear
translation keys and an empty scale group (`8 + 3*152 + 616 + 4`); a
1,936-byte sample has zero rotation keys, 120 linear translation keys and no
scale keys. The walker accepts these and the archive regression covers all
7,962 Gamebryo blocks byte-exactly.

The separate `test_ntdlayout` experiment is **not evidence for this format**:
it tried 24 generic TRS permutations, assumed values of 12/16/12 bytes, omitted
the 8-byte NiKeyframeData header and the XYZ-rotation branch, and reported
10/104 fits. Its score was a consequence of testing the wrong grammar, and the
fitter has since been replaced with a structural check against the grammar above
(87 of 87 sampled blocks consumed exactly).

### `NiTransformData`: the channel-preserving codec is done and the writer is open

The codec now round-trips **4,412 of 4,412** shipped `NiTransformData` blocks
byte-for-byte, so `isWritableKeyframeType` accepts `NiTransformData` and
`NiKeyframeControllerData` and the writer rewrites them. The grammar above is the
only one; there is no earlier three-channel variant, and an attempt to add one
(guessing a `version < 10.2.0.0` split) was removed once nifgen showed a single
layout.

What made it work, in the order the errors had to be found:

1. **`NiTransformDataRaw`** (in `nifblockfile.hpp`) stores the block as the file
   has it: per-channel `KeyGroup`s each carrying their own count, interpolation
   type, times, values and tangents. The flat `Nif::TransformKeyframe` cannot
   represent per-channel counts, interpolation, tangents or independent times, so
   it was never able to round-trip this block and no amount of fixing the decoder
   would have helped.
2. **The XYZ rotation channels are scalar**, one float per axis. They were being
   decoded with a value width of 4, which read three times too much per key and
   desynchronised the translation and scale groups that follow.
3. **A block slice for containers at or below 10.1.0.106 included the
   inter-block zero tag.** `splitBlockRegion` recorded `blockStart` before
   consuming that tag and sliced the payload from there, so every field in those
   blocks was shifted by four bytes. The walk itself was unaffected, which is why
   all 123 blocks in the sample file still split correctly and the file still
   re-opened - the corruption was invisible except to a codec reading
   `block.data`. The serializer now re-emits the tag for those versions, so the
   round-trip is preserved.

The 336-byte block that pinned this down was confirmed against nifgen, which
reports `num_rotation_keys=1`, `rotation_type=XYZ_ROTATION_KEY`, three axis groups
of two quadratic float keys, four quadratic Vector3 translation keys and two
quadratic scalar scale keys - 336 bytes exactly, with the archive block being
340 including its footer. Reading the payload shifted by four turned that into
`num_rotation_keys=0`, which then read the translation channel's own count as a
rotation type and made the block undecodable.

`flatToRaw` in `nifanimationwriter.cpp` preserves each channel's own key count and
time base and samples the edited frames onto it. Resampling every channel onto the
frame list's length instead would silently lengthen an animation: a block whose
translation channel holds 20 keys would gain 21.

### Quaternion rotation keys are covered, byte-exact, on the shipped corpus

`NiTransformData` was previously described as having its XYZ (rotType 4) branch
exercised but not the quaternion branch. That is no longer true; the census in
`testRealArchiveKeyframeCodecRoundTrip` now records the rotation layout of every
sampled block and asserts both shapes are present and exact:

    NiTransformData rotType=0 groups=0 729    (no rotation keys)
    NiTransformData rotType=1 groups=1 606    (quaternion keys)
    NiTransformData rotType=3 groups=1 3      (quaternion keys with T/B/C)
    NiTransformData rotType=4 groups=3 3074   (XYZ axis KeyGroups)
    examined=4412 byteExact=4412 failures=0 mismatches=0

All 4,412 sampled shipped blocks round-trip byte-exact, which includes the 609
quaternion-keyed ones - the quaternion decode/encode branch is verified against
real files, not just the fixture. The writer path has the same coverage:
`testUneditedSaveIsByteIdentical` samples clips whose rotation channel is
quaternion-keyed as well as XYZ-keyed (rotTypes on shipped meshes: 0:13, 1:2,
3:2, 4:19 unedited saves, 36/36 byte-identical, 0 downgraded).

One nuance on the grammar: `rotation_type` is only read when
`num_rotation_keys != 0`, which is why 729 blocks are recorded as rotType 0 with
no groups - that is a tag default, not an actual type field in the file.

### An unedited save is now byte-identical; an edited channel is reported

Two bugs sat on the path between the timeline and the writer.

**Scale was never loaded.** `loadAnimationFromNif` copied translation and rotation
from the parsed keyframe and left `sx`/`sy`/`sz` at their defaults of 1.0, so
saving a clip the user had merely opened wrote a constant 1.0 over the node's real
scale channel. It now copies the scale.

**Every rotation went through Euler angles.** The loader converted the stored
quaternion to Euler angles and never set `hasQuat`, so the writer rebuilt a
quaternion from those angles. That conversion is not the identity, so a rotation
nobody had touched came back slightly different on every save. The loader now
carries the quaternion the file actually stores, and `onSaveNif` uses it unless the
Euler angles no longer match what it implies - which is what happens when the
timeline moves the node.

**Unedited channels kept their curves anyway.** `flatToRaw` rebuilt every channel
from the flat frame list, which carries values only, so every channel came out
linear: a quadratic spline became a straight line and the animation played
differently while still looking right on a static frame. Each channel is now
compared against the decoded original and passed through whole - interpolation mode
and tangents intact - when the edit did not move it. The comparison is bit
equality, not a tolerance, so a small real edit is not mistaken for no edit.

An XYZ-keyed rotation stores one float per axis, and a quaternion round trip is not
the identity there either, so `Nif::TransformKeyframe` carries the axis values
alongside (`euler` + `hasEuler`) and the writer uses them when they are present.

`writeKeyframesToNif` reports whether any channel had to be straightened, and the
editor says so rather than letting it pass: a channel that actually moved cannot
keep a non-linear mode, because the edited keyframe list has nowhere to put one.
That is a real limitation of the flat edit format, not a bug, and it is now visible
instead of silent.

`test_nifanimation::testUneditedSaveIsByteIdentical` covers this over shipped
Oblivion meshes: **37 patched, 37 blocks byte-identical, 0 downgraded**, against a
corpus where 5,107 non-linear channels are in reach. Whole-file identity is not
asserted, because these clips drive several controllers and the harness holds frames
for one block.

**Resolved.** The editor's loader now reads animation through `NifBlockFile`'s
strict codec via `animationChannels()`. `NifBlockFile::controllerTargetName()`
resolves a controller's target node by searching the controller data for a node
ref, covering chained or non-direct controller references. `test_nifanimation`
passes 18 tests, and `test_ntdlayout` passes 4 tests, including the real-archive
`animationChannelsMatchRawChannels()` check.

### A controller sequence *is* a clip; the node match was over-constraining

The writer required a controller to be reachable two ways at once: named by an
`NiControllerSequence`, and referenced directly by a node whose name matched the
caller's. On shipped Oblivion meshes the intersection is always empty, because
the animated nodes there hang off a `NiMultiTargetTransformController` rather
than pointing at a keyframe controller themselves. So no file qualified.

`patchBethesdaNif` now treats a named clip's controller set as the clip. When the
caller names a clip and the sequence owns keyframe controllers, those controllers
are patched; the node name remains the display identity of the edit rather than a
precondition for making it.

**Naming no clip is also a scope, not an absence of one.** With an empty clip name
the writer used to fall back to node-name matching alone, which finds nothing on a
shipped mesh for the same reason above, and there was no clip fallback either
because it was gated on a non-empty clip set. It now takes the union of the
controllers the file's own `NiControllerSequence`s name. That is what lets
`testRealArchiveKeyframeWriteBack` reach `channelsPatched > 0` on a real mesh.

Measured on the base archive, the writer's own census:

| | before | after |
|---|---|---|
| no clip found (`noClip`) | 164 | 81 |
| clip found, data block unresolved (`noDataBlock`) | 0 | 83 |

83 files now reach the data-block stage, and with the channel-preserving codec in
place they resolve and are rewritten. The real-archive write-back census now
reports `notWritable=0`, and `testRealArchiveKeyframeWriteBack` edits a shipped
mesh, re-opens it, checks the block's own channel counts and time base survived,
and checks the edited translation values landed on those times.

### `keyframeDataBlockFor` now resolves by search instead of by offset

A `20.0.0.4` `NiTransformController` is **30 bytes**, and no candidate field
list accounts for all of them:

```
ff ff ff ff 2c 00 00 00 80 3f 00 00 00 00 ff ff 7f 7f ff ff 7f ff 00 00 00 00 06 00 00 00
```

- the six-field `NiKeyframeController` chain is **21 bytes**
- `NiTimeController` with frequency/phase/start/stop is **33 bytes**
- offset 0 is the null `next_controller`, offset 4 is `flags` (44), and the
  interpolator ref lands at offset **26**

Reading the trailing u32 is right for a `20.2.0.7` `NiKeyframeController`, whose
`data` is the last field, and wrong for every `NiTransformController`, which
appends `unknown_q_q_speed_integer` after it.

Two offset-based repairs were tried and reverted, the second after it resolved
*fewer* controllers than the trailing read and broke `test_nifblockfile`'s
invariant that more than half of all controllers resolve. Guessing field lists
failed twice.

**What works is not guessing the offset at all.** A real ref points at a block
whose type is an interpolator or a keyframe data block, and nothing else in
these blocks reliably does. So the function scans the block at every byte offset
- unaligned, because `manager_controlled` puts a one-byte field mid-block - and
takes the first candidate that leads all the way to a data block. The interpolator
hop searches the same way, since its data ref also moved between generations.

Because a wrong candidate dead-ends instead of resolving, a stray u32 that
happens to be a valid block index cannot outrank the real chain.

Effect on the base archive:

| | before | after |
|---|---|---|
| `noDataBlock` | 83 | 78 |
| reach the writability gate (`notWritable`) | 0 | 5 |

The 5 that now reach the gate are accepted by `isWritableKeyframeType`. The
`NiTransformData` codec round-trips byte-for-byte, and the editor writes the
channel-preserving raw payload instead of the flat keyframe list.

### Residual census: 12 `noDataBlock`, 3 `decodeFailed`, and an interpolation word now proven

The split between "the controller exists" and "the controller's data block is
reachable" is small now. The remaining twelve unresolved files all report a
`NiTransformController` block whose u32 words do **not** contain any ref to a
keyframe-data or interpolator block - only spurious refs to `NiMaterialProperty`,
`NiTexturingProperty`, `NiNode`, or nothing (they resolve by scanning, which is
what `keyframeDataBlockFor` already does; on those blocks there is simply no
path to a `NiTransformData`). A static-interpolator `NiTransformController`
carrying no data ref has no animation to write; the honest outcome of the
writer is to refuse, not to guess. Connecting those files to any byte-rewrite
would need either the real `NiBlendTransformInterpolator` that spans them or a
format revision in `bs_header.bs_version`, neither of which the census shows is
addressable from the controller block alone.

The three `decodeFailed` files all decode to `NiTransformData` blocks in files
that claim `version=10.2.0.0`, with identical heads to the passing
`20.0.0.4` blocks:

```
01 00 00 00 04 00 00 00 02 00 00 00 02 00 00 00 00 00 00 00
```

The 20.0.0.4 paths parse this as `num_rotation_keys=1, rotation_type=4`, then
three quadratic axis groups. A 10.2.0.0 file neither carries the
`*order*` float nor the same KeyGroup framing at the exact same offsets, and as
soon as the XYZ `KeyGroup` decode runs into the 10.2 byte layout the read drifts
into an "empty only" translation group - so `translation.count` becomes 0 and
the census counts it as no frames. This was masked before because
`decodeKeyframeGroup`/`skipKeyframeGroup` accepted `interpolation == 0` for a
non-empty group (0 is only valid when the count itself is 0). An `interpolation`
word of 0 is now rejected in both, so those files are decode failures we can
attribute to a stale format rather than silently to a 20.x layout. Runtime
writes for them are refused by the byte-exact precondition exactly as before;
no valid byte stream is affected (the archive codec census is still
`4412/4412` exact).

`NiStringPalette` in a pre-20.1.0.1 container is **not** a counted list of sized
strings. It is a single length-prefixed blob holding the palette's strings back
to back, each NUL terminated, and a `ControlledBlock`'s name offset is a
position in that blob. Verified against a shipped palette block:

```
64 00 00 00 "SecretDoor02\0NiTransformController\0CastleIntNarrowSecretDoor02\0"
^ 0x64 = 100, the blob length
```

Both earlier attempts were wrong: reading a count consumed the first string's
own length as that count, and treating it as a run of individually sized
strings assumed a framing that is not there. `stringAtPaletteOffset` now reads
the blob, clamps it to the block actually present rather than rejecting a block
that declares more than it holds, and splits on NUL. It is a public accessor so
a caller can check a position without re-deriving the framing.

**The animated node name resolves.** Spot values on real files:
`Bip01 Pelvis`, `UPB`, `SecretDoor02`, `CastleIntNarrowSecretDoor02`.

One more thing had to change for that to be visible: `clipNamesByController`
inserted unconditionally, so when a file holds two sequences naming the same
controller, the second - whose name did not resolve - overwrote the first's
that did. It now only takes a name when it has a better one to offer.

**The chain still closes zero times, and the reason is now measurable.** The
files that carry a node pointing at a keyframe controller and the files that
carry an `NiControllerSequence` are largely *different* files in the base
archive:

- 164 files have a keyframe controller and 84 of 91 nodes in a typical one
  resolve to one, but those files have **no** `NiControllerSequence`
  (`seq=0`).
- The files that do have sequences (`seq=2`) have very few nodes and **none**
  of them point at a keyframe controller (`refHits=0`).

So `noClip=164` is no longer a parser failure - both halves now read
correctly. It reflects that Oblivion's base mesh archive stores its sequences
in files whose nodes are driven by `NiMultiTargetTransformController` rather
than by a direct node-to-keyframe-controller reference, and the writer only
follows the direct reference. Following the multi-target form, or accepting a
sequence's controller set without a node-name match, are the two ways forward.
Neither is a parsing bug, and both are behaviour decisions that should be
made deliberately.

### `NifParser` loads pre-20.2.0.5 containers

`Gamebryo::parseHeaderVariant` used to match the magic line exactly:

```cpp
if (magic != "Gamebryo File Format, Version 20.2.0.7") return false;
```

Every NIF in an Oblivion archive is `20.0.0.4`, so `NifParser` rejected it
before reading a block: 3,980 of 3,980 archive members rejected, 0 loaded.
The view layer - the reader the viewport and the asset converter use - could
therefore not open a single shipped Oblivion mesh, even though `NifBlockFile`
walked all of them.

**Done.** Four separate version assumptions were in the way, all fixed:

1. *The header.* The magic line is matched against the version shape rather than
   one literal, and every version-dependent header field is gated the way
   `NifBlockFile` gates it: endian byte from 20.0.0.3, block-size table from
   20.2.0.5, string table from 20.1.0.1. With no size table the reader borrows
   `NifBlockFile`'s walk rather than reimplementing it.
2. *Block names.* A name is a header-string-table index from 20.1.0.1 and an
   inline length-prefixed string below it. `parseAvPrefix` now branches on the
   version, mirroring `readStringAt`. Only the version can tell the two apart: in
   a file that has a table, reading a length always succeeds and silently yields
   the wrong name.
3. *The AV prefix.* `parseAvPrefix` hardcoded `flags` as a `u32` and read no
   `velocity`, no property list and no old-stream node effect list. All four are
   version-gated in `walkNiAVObject`, and `bsVersion` - which comes from the
   header and is *not* the same magnitude as the container version - is what
   selects them. For Oblivion it reads 11, not 172, which turns out to decide
   three of them at once: `flags` is a `u16`, the property list is present, and
   the node effect list is present. That is 106 bytes for a one-child `NiNode`,
   which is exactly what the byte-exact walker produces.
4. *Block offsets.* `walkedBlockOffset` points at the block's slot in the region,
   which on a pre-10.1.0.107 container is the inter-block zero tag, while the
   slice length excludes that tag. So the offset moves past the tag and the
   length stays the payload length; adding the tag to both would read the tag as
   the first field.

`test_nifblockfile::viewLayerParserOpensOblivionMeshes` samples 800 shipped
Oblivion meshes: **800 attempted, 800 loaded, 800 built a Node tree**, up from 0.

Note that (3) means the view layer's field layout deliberately follows the
walker rather than nifgen for this generation, because the two disagree about
the header `bs_version` and the walker is the one that splits all 7,962 archive
members byte-exactly. See the note on the unexplained `extra_data_list` entries
in `walkNiObjectNET` for the same shape of problem.

This does not contradict `test_nifskinning`'s "8/8 shipped files load": that test
reads loose `.nif` files from `OPENCK_DATA_DIR`, which is Starfield content
(`20.2.0.7`). Both generations now load.
3. **Particle FX.** The NIF particle block parser
    (`NifParticleSystem`/`NifPSysEmitter`, parse + write in
    `nifrecord.cpp`, dispatched in `nifparser.cpp`) is built, and particle
    editors exist (`ParticleEffectsEditor`, `ParticleRenderer`,
    `ParticleSystem`, `ParticleBundle`, LOD presets, projectile
    bindings).

    **Remaining verification:** display-dependent visual confirmation of the
    live in-viewport particle preview.

    **Status 2026-09-13:** In-viewport preview is wired and the simulation
    core is now headlessly tested.
    - `ParticleSystem` (the Qt/GL wrapper in `src/view/window/`) owns a
      `QTimer` and is driven by `NifViewportWidget`'s particle toolbar
      (play/pause/stop); `loadNif` calls `initParticleSystems()`, which parses
      the NIF's particle effects and shows the toolbar, and `renderMesh()`
      draws the live particles through `ParticleRenderer`.
    - The simulation math was extracted into a GUI-free
      `ParticleSimulation` (`src/model/tools/particlesimulation.*`): emission
      rate, lifetime jitter, spread/velocity bias, gravity, colour/size curves
      and a max-particle cap, using a reproducible LCG so results are
      deterministic. `ParticleSystem` now delegates to it and mirrors the
      particles for the renderer.
    - `test_particlesimulation` (9/9) covers emission, the max-particle cap,
      lifetime expiry, gravity, colour/size-over-lifetime, velocity bias,
      seed determinism, and reset.
4. **NavMesh reachability.** NavMesh generation works but uses centroid-based
    cell assignment; a reachability flood-fill pass is a documented residual.

    **Status 2026-09-09:** Added `NavMeshTools::largestReachableComponent` â€” a
    4-connected flood-fill over the row-major walkable cell grid that returns
    the largest connected component and (optionally) the total component
    count. `NavMeshGenerator::voxelFilter` now builds the walkable grid, runs
    the flood-fill, and prunes triangles/cells whose centroid cell is not in
    the largest reachable component, so disconnected floating islands are
    dropped. `NavMesh.componentCount` exposes the pre-prune component count.
    3 new tests added (`testLargestReachableComponent`,
    `testLargestReachableComponentSingle`, `testVoxelFilterDropsDisconnectedIsland`);
    `test_navmeshtoolkit` 21/21 pass.
5. **In-viewport object manipulation** (move/rotate/scale placed references
    in the render window). `NifViewportWidget` implements this: an
    `EditMode` (Select/Move/Rotate/Scale) with gizmos (`m_translateGizmoVBO` /
    `m_rotateGizmoVBO` / `m_scaleGizmoVBO`), grid/angle snapping,
    `refTransformPreview`/`refTransformCommitted` signals, and
    `setCellReferences`/`setSelectedRefIndex` for placed references.

    **Done:** `MainWindow` connects `refTransformCommitted` to an undoable
    write-back that snapshots the `RefrRecord`, applies the transform via the
    shared `RefrRecord::applyTransform`, and pushes an
    `EditRecordCommand<RefrRecord>` onto `Data::getUndoStack()`. Reference
    transform undo/redo is covered by `test_editor_writeback`
    (`testRefrTransformUndoable`) alongside the other record editors.
    **Remaining verification:** in-render-window 3D playback is wired for
    rigid animation, skinned animation, and particles; the remaining checks
    need a display and are scoped in Â§8.
6. **Mod-manager integration** (Mod Organizer 2 / Vortex).
    `ModManagerDetection` (detect/detectMO2/detectVortex/profiles/
    `getInstalledMods`) and `ModManagerDialog` are built and wired into
    `MainWindow::on_actionModManager_triggered`. The INI/JSON parsing is
    factored into testable `parseMo2Ini` / `parseVortexField` helpers;
    `test_modmanager` covers profile, gamePath, modsDirectory, selectedProfile
    and Vortex field extraction. **Done 2026-10-08:** deployment consumption —
    `ModDeploymentResolver` parses the real Vortex deployment manifests and MO2
    modlist priority, resolves deployed/staged asset paths and hardlink status,
    and the dialog surfaces it (deployed files, source mods, link status,
    asset resolver); `test_modmanager` 14/14 including the real-manifest gate.
7. **OBScript editor** â€” lexer + parser core done: `ObScript::Lexer`
   (`libs/files/esm/obscriptlexer.hpp/.cpp`) tokenizes reserved words,
   identifiers, int/float literals, strings, operators, newlines and `;`
   comments; `ObScript::Parser` (`libs/files/esm/obscriptparser.hpp/.cpp`)
   builds an AST via recursive descent: expressions with full operator
   precedence (`|| && == != < > <= >= + - * / %`, unary `- ! ~`, calls,
   field access, indexing, parenthesised grouping, literals) and the common
   statements (`function`/`endfunction`, `if`/`elseif`/`else`/`endif`,
   `while`/`endwhile`, `for â€¦ to â€¦`/`endfor`, `return`, `let`/`set` and bare
   assignment, expression statements, and the optional `begin â€¦ end`/
   `endscript` wrapper). The parser reports the first syntax error with its
   line. `test_obscript` (8/8) covers the lexer; `test_obscriptparser` (15/15)
   covers functions, if/elseif/else, loops, precedence, calls/postfix,
   assignment/`let`, the `begin` wrapper, unary/logical operators and four
   error cases. The AST stores children in `std::vector` (Qt's `QVector`
   copies on reallocation and so cannot hold `unique_ptr`).
   The editor UI is in place: `ObScriptHighlighter`
   (`src/view/window/obscripthighlighter.hpp/.cpp`) classifies each source
   line into spans (control-flow / type / keyword / string / comment / number /
   operator) via the pure, testable `classifyObScriptLine`, and
   `ScriptEditorDialog` (`src/view/window/scripteditordialog.hpp/.cpp`) edits a
   script's SCTX source with that highlighter plus a live syntax-check status
   line (from `ObScript::parse`). `ObjectWindowDialog::editSelected` now has a
   `CkId::Type_Scpt_` case that opens it and writes the edited text back to
   `ScriptRecord::scriptText` (marking the record modified).
   `test_scripteditor` (11/11) covers span classification (incl. comments
   inside strings and escaped quotes) and the dialog's valid/invalid syntax
   status.
    The semantic binder is in place: `ObScript::bindProgram`
    (`libs/files/esm/obscriptbinder.hpp/.cpp`) builds a symbol table
    (functions, parameters, locals, globals), reports duplicate declarations
    as errors (duplicate function, parameter, or local), and collects
    references that do not resolve locally into `referencedExternals`
    (typically the game's native functions/properties); an optional
    `knownExternals` set suppresses entries a caller already knows.
    `ObScript::completionEntries` returns a sorted word list of keywords,
    declared symbols, and unresolved references. `test_obscriptbinder`
    (11/11) covers the binder and the completion word list.
    Autocomplete is wired in: `ScriptEditorDialog` attaches a `QCompleter`
    (via a `QStringListModel`) to the editor through an event filter and
    triggers it on Ctrl+Space; the word list refreshes with each syntax
    check.
    The compiler and game-specific native type catalog are implemented; the
    remaining unsupported runtime behavior is the game's actual execution of
    the emitted bytecode, which is outside the editor scope.

    **Status 2026-09-13:** Both remaining pieces are done.
    - Compile-to-bytecode: `ObScript::BytecodeProgram` +
      `obscriptbytecode.hpp` define a stack-based opcode set (control flow,
      arithmetic, comparison, bitwise, logical, stack, variables, calls) and
      `obscriptcompiler.hpp/.cpp` emits it from the AST with jump patching,
      a symbol table for variables, and expression compilation.
    - Type checking: `obscripttypechecker.hpp/.cpp` checks a program against
      a `NativeCatalog` of game functions/properties (`builtinCatalog()`
      provides the common Bethesda natives). It reports wrong argument
      count/type, calling a property as a function (errors), and unknown
      functions (warning).
    - `ScriptEditorDialog` now shows the first type error (red) or warning
      (amber) after a successful parse, or "Syntax and types OK" (green).
    - Tests: `test_obscriptcompiler` (8/8) and `test_obscripttypechecker`
      (8/8).
8. **Starfield-specific feature slots** (model/UI baseline plus validated
   integrations):
   spaceship editor, galaxy view, worldspace/planet-generation editors
   (PNDT planets, OPAL placement), reflection probes, crowd-region authoring,
   morph/face-gen editor, RoboVoicer (TTS pipeline), Houdini integration.

   **Status 2026-09-13 (worldspace/planet-generation editors):** the
   PNDT-planet and OPAL-placement editors are done at the model + UI level.
   - `PlanetDefinition` (already modelled + JSON round-trip) now has a
     `PlanetEditorDialog` exposing editor id, star system, day length,
     gravity/temperature, a biome table (name/colour/coverage), a checkable
     trait list (from `commonTraits()` plus customs) and a resource table,
     with Load/Save JSON.
   - `OpalList` gained `toCsv()` / `saveFile()` (CSV-quoted round-trip) and a
     `OpalPlacementDialog` that displays the header/rows in an editable table
     with add/remove row and Load/Save `.opl`.
   - Both dialogs are wired into the Tools menu
     ("Planet Editor...", "OPAL Placement Editor...").
   - `test_opallist` extended with a CSV round-trip case (8/8). The planet
     model is covered by `test_planetdefinition`.
   - `StarfieldToolsDialog` (all remaining slots, wired to the Tools menu):
     Spaceship editor (identity, reactor/grav/shield/engine, cargo/crew,
     mass/hull, module table), Galaxy map with a painted star-system view
     (`GalaxyViewWidget`: fit-to-view circles, click-to-select) plus system
     list and planet table, Reflection Probe editor (position, radius,
     resolution, projection, brightness, shape), Crowd Region editor
     (behavior, volume, density, member weights), Morph/Face editor (race,
     clamped value sliders as a channel table seeded from commonChannels),
     RoboVoicer (voice-line plan table + run that reports what a real
     `IVoiceSynthesizer` backend would synthesize), and a Houdini bridge tab
     that previews the generated interactive/batch command.
   - `test_starfieldtools` (11/11): JSON round-trips for all five models,
     the voice runner (success / null-engine / unavailable-engine), and the
     Houdini command builder.
    The previously deferred items are closed where the repository can validate
    them: PNDT/MRPH/ship/OPAL/galaxy/crowd/reflection encoders, SAPI voice
    playback, and native Houdini-side command scripts are implemented above.
    Undocumented reflection payloads and FaceFX runtime playback remain
    intentionally out of scope.

    **Status 2026-09-14 (leftovers closed where validatable):**
    - Binary encoders:
      - **PNDT (Planets):** `PlanetCodec::toRecord/fromRecord`
        (`src/model/tools/planetcodec.*`) maps PlanetDefinition onto the real
        PNDT layout â€” EDID/ANAM exactly, TEMP via the numeric temperature
        string, DENS/PHLA/RSCS seeded from the record under edit or shipped
        defaults. `test_planetcodec` 6/6, incl. 10 real PNDT losslessly.
      - **MRPH (Morphable Objects):** `MrhpRecord` now parses TCMP (morph
        path), MOBC (flags), TMPP (template path) as typed fields alongside
        EDID, with raw subrecords preserved. Surveyed 998 records (998 MOBC,
        976 TCMP, 191 TMPP). `test_morphrecord` 3/3 â€” 20 real records round-
        tripped byte-exact (17 with TCMP, 7 with TMPP, 0 failures).
      - **Ships:** composite COBJâ†’FLSTâ†’GBFM chain (no single SHIP record).
        Done this round:
        - `GbfmRecord` now parses the BFCB component architecture into a
          derived view (`GbfmComponent`: type name + its subrecords) while
          preserving `rawSubRecords` byte-exactly. Typed accessors extract
          `TESFullName_Component::FULL`, `BGSKeywordForm_Component::KWDA`
          (`u32List` flattens both the one-subrecord/many-value KWDA shape and
          the one-value-per-occurrence FLKW/FLFM shape), and
          `BGSFormLinkData_Component` ITMC/FLFM/FLKW.
        - `ShipPartCodec` (`src/model/tools/shippartcodec.*`) maps a GBFM to a
          `ShipPartDefinition` and writes it back; every opaque component
          (Blueprint_Component's BUO4, the NVNM navmesh blob, â€¦) rides along
          untouched, so an untouched apply is byte-exact.
        - `ShipCompositeResolver` walks COBJ â†’ CNAM â†’ FLST â†’ LNAM â†’ GBFM and
          produces `ShipComposite` (recipe, form list, variant form ids +
          resolved editor ids), with a case-insensitive id lookup helper (the
          collections' own `searchId` is case-sensitive while the game is not).
        - `test_shipcomposite` 8/8 against real Starfield.esm: component
          parsing, 15 GBFM byte-exact round-trips, 15 no-op applies, a real
          chain (`co_SMS_FuelTank_Dogstar_M50_Ulysses` â†’
          `SMSSet_FuelTank_Dogstar_M50` â†’ 2 variant GBFMs), the ship
          blueprint decode (25 records / 1,267 items / 0 stride failures) and
          the crowd component decode.
        - **Component layouts** are now taken from xEdit's published
          `wbDefinitionsSF1.pas` (MPL) rather than guessed, which unblocked
          two components the earlier note called opaque:
          - `Blueprint_Component::BUO4` â€” the module placements (Base Item
            GBFM, Construction Object COBJ, Vec3PosRot 3+3 floats, Part ID),
            a fixed 36-byte stride. This is the actual ship composition.
          - `BGSCrowdComponent_Component` â€” CDND density, CDNS population
            count, and per-population STRV name + FLTV scale.
        Genuinely opaque: `ParticleSystem_Component` (PTCL) and
        `HoudiniData_Component` (PCCC) are `wbReflection` data streams â€”
        preserved byte-exactly but not semantically decoded (xEdit blocks
        override-copying them too). (`ReflectionProbes_Component` was in this
        list until 2026-09-14; it has zero shipped instances and the real
        probe data is `Volumes_Component::VLMS`, now decoded â€” see below.)
        NVNM (navmesh) is defined but large; it rides along as a raw
        subrecord.
      - **OPAL placement lists:** the real binary `.opl` format is now
        decoded and implemented (the earlier CSV/header version was a guess).
        Found via the ten shipped lists under `Content/OPAL/` â€” all 3,311
        entries parse with zero trailing bytes. Layout: `uint32 version` (=3),
        `uint32 count`, then per entry `uint32 nameLen`, name + NUL, `uint32
        payloadLen` (0 or 24), payload (24 = 6 floats: pos xyz + rot xyz),
        `uint64 trailer` (high 32 always 0; low 32 = FormID). `OpalList` was
        rewritten to this layout (payload kept as raw bytes for exact
        round-trip), the dialog now shows name/transform/FormID, and
        `test_opallist` 7/7 â€” including a byte-exact round-trip of all ten
        shipped files.
      - **Galaxy â€” DONE 2026-09-14.** The galaxy map *is* an ESM record after
        all: `STDT` (Star), 123 in Starfield.esm. The earlier note missed it.
        `StdtRecord` (`libs/files/esm/stdtrecord.*`) stores subrecords raw and
        round-trips byte-exactly, with typed accessors for the galaxy fields:
        `ANAM` name, `BNAM` system parsec location (3 floats â€” the map
        position), `DNAM` system id, `ENAM` colour, `SNAM`/`PNAM` links. The
        star catalogue data (catalogue id, spectral class, magnitude, mass,
        habitable zones, HIP, radius, temperature) lives in the
        `BGSStarDataComponent_Component` base-form component, parsed from its
        `DATA` layout per xEdit. `test_starrecord` 5/5: 30 stars with all
        fields, 123 scanned / 122 distinct system ids, byte-exact round-trip,
        and REFL schema decode.
      - **Crowd â€” DONE (component):** `BGSCrowdComponent_Component` (density,
        population count, per-population name/scale) is decoded on GBFM.
      - **ReflectionProbes â€” RESOLVED 2026-09-14 (was looking in the wrong
        place).** Searched *every* installed master (Starfield.esm,
        BlueprintShips 290 MB, SFBGS00D 97 MB, all DLC/mod masters) and the
        Creation Kit itself:
        - `ReflectionProbes_Component` has **zero shipped instances** â€” xEdit
          defines it, nothing emits it. It was never the right target.
        - The CK's real reflection-probe system is cell/volume based: its
          binary references `ProbeGridVolume`, `ReflectionProbeCellComponent`
          and `ReflectionProbeInstanceData`, and a "Reflection Probes" toolbar
          action, and `E:\BuildAgent\...\Genesis\BSMain\BSReflectionProbe.cpp`.
        - The shipped representation is **`Volumes_Component::VLMS`** (present
          on STAT/REFR/GBFM in every master) plus `XVOI` â€” "Volume Reflection
          Probe Offset Intensity" â€” on references.
        - `parseVolumePayload` (`libs/files/esm/baseformcomponents.*`) decodes
          VLMS: `uint32 count`, then per entry `uint32 type` (1/3/5),
          row-major `float[16]` matrix, 3 floats, and a type-specific tail
          (1â†’1, 3â†’2, 5â†’3 floats) per xEdit's `wbVLMSTypeDecider`. Validated
          against the whole master: **11,765 VLMS subrecords, every one
          consuming exactly its own size, 0 failures** (types 1:114, 3:549,
          5:18223). `test_shipcomposite::testVolumeComponent` pins a sample.
        - `parseReflectionStream` (`libs/files/esm/reflectstream.*`) also now
          reads the `BETH`-framed REFL schema (root type + field names), so
          that stream is no longer an opaque blob. Field *values* still need
          the per-type layouts nobody has.
        So the probe geometry/data is decodable from shipped files; the
        remaining gap is only the *semantics* of the volume `type` codes,
        which neither xEdit nor the CK expose.
    - Voice/Houdini: done (see above).
    - Voice playback: `SapiVoiceSynthesizer` renders lines to WAV through
      the in-box Windows speech engine (System.Speech over SAPI in a helper
      process â€” no ATL/SDK linkage; ~1 s per call), `runVoicePlan` uses it
      whenever voices are installed (David/Zira/Haruka verified here), and
      the dialog offers playback of the first completed line through the
      existing `VoicePreview::playVoiceAudio` path. `test_starfieldtools`
      13/13 (2 new SAPI slots, skipping cleanly on voiceless machines).
    - Houdini scripts: `tools/houdini/export_ship.py` (ship geometry to FBX
      via a filmboxfbx ROP, `--node`/`--hip`) and `import_opal.py` (OPAL CSV
      rows to null locators with spare parameters, x/y/z honored when
      present) â€” the batch counterparts to the bridge's command builder.
      `py_compile` clean; both exit 2 with a clear message outside Houdini
      (no Houdini installed here to run them under).
 9. **Multi-game record dispatch** — foundation verified against real
    non-Starfield masters:
    `GameFormat` (`libs/files/esm/gameformat.hpp/.cpp`) detects the game
    family from master basenames + the LightMaster flag (`detectGame`), now
    also from the opened file's own basename (real files are named after the
    game, not "Skyrim.esm"/"Starfield.esm"), and exposes a per-game record
    registry (`gameSpecificRecords` / `supportsRecord`), now filled for
    Oblivion (PGRD/SPGD/LSPM), Skyrim (MATT/CLMT/LAIF/GRPA/GRPL/SNIP),
    FO4 (ASRC/LTEX) and Starfield. `test_gameformat` covers detection (all
    5 games) and every per-game registry (11/11). `test_multigame` parses real masters end-to-end through the
    existing `ESMReader`/`Header`: **FO4 `Fallout4.esm` (1.74M records) and
    Starfield `Starfield-Core.esm` (3.83M records) each read 400 records with
    0 errors and correct `detectGame`, and the base `.esm` masters correctly
    report no MAST entries** — proving the unified TES4 reader generalizes
    beyond Skyrim.
    **Cross-game migration done 2026-10-08 (Phase 9.2):** `ArchiveConverter`
    (`src/model/tools/archiveconverter.{hpp,cpp}`) rebuilds BSAs (0x67/0x68/
    0x69) and BA2s for any target game with per-payload verification;
    `RecordMigrator` (`src/model/tools/recordmigrator.{hpp,cpp}`) copies
    records across TES4-family plugins over the shared record core with
    EditorID collision renaming and explicit skip reasons; `MigrationDialog`
    exposes both (Tools > Cross-Game Migration). Four latent BSA-writer bugs
    were fixed grounding this on real archives (LZ4 length-15 extension,
    last-5-bytes match rule, no stored blocks in LZ4 frames, zero-length
    payloads). `test_archiveconverter` (7, real-data gate on the Oblivion
    GOTY `Oblivion - Misc.bsa`) and `test_recordmigrator` (6) pass.
     **Morrowind (TES3) is a genuine separate format:** its first record is
     `'TES3'` and stores `HEDR` *inline* (version/numRecords/nextObjectID as
     raw fields, not a subrecord) followed by per-month `GMST`/`NAME`/`STRV`
     calendar subrecords â€” the TES4 reader's `header.load()` desynced on the
     inline bytes and yielded 0 records.

     **Status 2026-09-12 (TES3 reader core â€” Phase 1):** the reader now
     accepts `'TES3'` masters end-to-end at the structural level:
     - `ESMReader::open` recognizes the `'TES3'` magic (`m_tes3` flag);
       TES3 record header is 16 bytes (name+size+unknown+flags, no formId),
       subrecord header is 8 bytes (name+uint32 size, no XXXX/compression).
       `readHeader`/`readNSubHeader`/`readSubHeader`/`skipGrupHeader`/
       `buildRecordIndex` all branch on `m_tes3`.
     - `Header::loadTes3` parses the inline `HEDR` subrecord (version float,
       file-type uint32, fixed 32-byte author, fixed 256-byte description,
       record count) plus `MAST`/`DATA`/`GMDT`/`SCRD`/`SCRS`. New
       `ESMReader::readFixedString(int)` reads a fixed-width string field
       inside a subrecord (TES3's HEDR author/description are flat fields,
       *not* subrecords â€” `readZString` over-consumed them).
     - `Data::continueLoading` takes a TES3 branch: read header, dispatch
       through the existing switch, drain remaining subrecords losslessly â€”
       no desync, no per-type loader required for a clean walk yet.
     - Verified against the real `Morrowind.esm` (79,837,557 bytes):
       **48,295 records walked end-to-end with zero desync** (`test_tes3`
       6/6: HEDR v1.2/type-1/48,295; full walk; record index first entry
       GMST@324; GMST NAME+STRV fully drained). `test_multigame::testMorrowind`
       is upgraded from detection-only to a full 400-record smoke walk.
     - TES3 GMST `STRV` holds a *variable-length string* for string globals
       (e.g. `sMonthMorningstar` â†’ "Morning Star"), a 4-byte float for
       numeric ones â€” the size field disambiguates.
     - Morrowind record registry added to `gameformat` (BODY/BSGN/CLOT/
       CREA/LEVC/LEVI/LOCK/PGRD/PROB/REPA/REGN/SNDG/SSCR â€” the types
       actually present in Morrowind.esm, per the walk histogram);
       `test_gameformat` 12/12.
    `detectGame` is now wired into the loader: `Data::preload` detects the
    game from the file's own basename, the MAST list and the HEDR flags and
    stores it (`Data::currentGame()`); `Data::isGameSpecificRecord(NAME)`
    answers whether a record code belongs to the detected game's registry,
    and the unknown-record warning names the detected game.
    `test_editor_writeback::testCurrentGameDetection` preloads the real
    `Starfield.esm` through `Data` (indexing 3.8M records in ~1 s) and
    asserts the detection (11/11 overall).
    TES3 Phase 2 scope (superseded by the statuses below): per-type record
    loaders for the Morrowind record types in the walk histogram (INFO/DIAL/
    CELL/STAT/NPC_ bodies etc. â€” ~40 types, mirroring the OpenMW
    `esm3/load*.cpp` layouts), a TES3 save/round-trip path with subrecord-
    diff gating, and the game-specific editors (Â§3.8).

     **Status 2026-09-12 (TES3 generic record + save â€” Phase 2a):** the
     entire Morrowind format now loads and saves through one generic record,
     no per-type loader required:
     - `Tes3Record` (`libs/files/esm/Tes3record.hpp/.cpp`) preserves the
       16-byte header (type/size/unknown/flags), the first `NAME` subrecord
       (raw payload kept verbatim; editorId decoded as Latin-1 so non-UTF-8
       bytes like `0x92` survive), and every other subrecord positionally in
       load order. `save()` replays them in order, adding a `NAME` only when
       one exists.
     - `ESMWriter` gained a TES3 mode (`setTes3`): 16-byte record headers,
       8-byte subrecord headers with uint32 sizes, NUL-less zstrings, no XXXX,
       and a 320-byte HEDR record-count patch offset. `Header::save` writes
       the inline TES3 `HEDR` (version/type/fixed 32-byte author/fixed
       256-byte description/count) plus `MAST`/`GMDT`/`SCRD`/`SCRS`.
     - `Data` stores Morrowind records in `QHash<NAME, IdCollection<Tes3Record>*>`
       keyed by record code (`tes3CollectionFor`), assigns synthetic form ids
       (unique even for `NAME`-less LAND/PGRD), registers Qt models lazily,
       and `allCollectionsWithTypes`/`getCollectionByType` branch on
       `GameFormat::Game::Morrowind`.
     - `Data::saveTes3Records` replays `pluginOrder` flat (no GRUPs) and
       writes each record directly so the record header flags survive;
       `Document::save` takes a TES3 branch.
     - 9 new `CkId::Type`s: BODY/LEVC/LEVI/LOCK/PGRD/PROB/REPA/SNDG/SKIL.
     - `test_tes3roundtrip` (new, gated on the real Morrowind.esm): full
       48,295-record load with **exact per-type counts** (GMST 1449, NPC_ 2675,
       STAT 2788, DIAL 2358, CELL 2538, LAND 1390, PGRD 1194, BODY 1125, â€¦)
       and a **byte-identical** save of the whole 79,837,557-byte master.
    TES3 Phase 2b scope (superseded by the statuses below): component-backed
    editors for the Morrowind record types (the generic record edits
    losslessly but exposes raw bytes only), and the game-specific editors
    (Â§3.8).

     **Status 2026-09-13 (TES3 component-backed editing â€” Phase 2b):**
     - `Tes3Record` gains `parseComponents()`, called after `load()`, which
       extracts display/edit components from the raw subrecords: `TESFullName`
       (FULL), `TESModel` (MODL/MNAM), `TESTexture` (ICON/ICO2), and the new
       `Tes3Data_Component` (`tes3_components.hpp`) which captures the DATA
       subrecord bytes and exposes them as a hex-edit property. The save path
       still replays the original raw subrecords, so untouched records remain
       **byte-identical** (the 79,837,557-byte round-trip test still passes).
     - `Tes3Record` added to the `FOR_EACH_COMPONENT_RECORD_TYPE` resolver
       macro, so the Object Window's generic `editSelected` path opens
       Morrowind records through `QtFormDialog` like any other record type.
    TES3 Phase 2c initial scope (superseded below): type-specific DATA parsing
    (the current DATA editor is generic hex), edit-through-component write-back
    wired into the UndoStack, and specialised editors for Morrowind
    record families.

     **Status 2026-09-20 (component write-back â€” Phase 2c core):** done.
     - `Tes3Record::operator==` now includes `components` (was raw-only), so
       `EditRecordCommand::hasChanged()` detects form-dialog edits; the
       component `clone()`/`copyFrom()`/`isEqualTo()` set was already
       complete, so pushâ†’undoâ†’redo works through the standard UndoStack.
     - `Tes3Record::save()` emits component values for FULL/MODL/MNAM/ICON/
       ICO2/DATA at their load-ordered positions when they differ from the
       parse of the last raw occurrence, and appends component values for
       subrecords the source lacked (fixed FULLâ€¦DATA order). Untouched
       records replay raws verbatim and stay byte-identical. The
       last-occurrence rule matters: parse is last-wins for duplicates and
       lossy for non-UTF8 bytes, so byte comparison flagged untouched
       records as edited (+27 KB drift on the full master, caught by the
       byte-identical test). NAME edits now go through `writeSubZString`
       (NUL-less in TES3 mode) instead of appending a stray NUL.
     - `testSyntheticComponentWriteBack` (always runs, no fixture): synthetic
       Morrowind.esp with two CLOTs â€” untouched save byte-identical;
       FULL+DATA edit survives save/reload at original positions with MODL
       intact; undoâ†’saveâ†’reload restores the original bytes exactly;
       redo re-applies; MODL added to a MODL-less record is appended.
     Full Morrowind.esm round-trip still byte-identical (48,295 records);
     suite 130/130, zero-warning build (also fixed a pre-existing C4477
     `%d`â†’`%lld` in `subrecordsnapshot.hpp` that kept the gate red),
     lint clean.
    TES3 Phase 2c type-specific DATA scope (completed below): the generic
    hex editor stays only for unvalidated layouts.

     **Status 2026-09-20 (type-specific DATA parsing):** done for every
     DATA group with a survey-proven layout.
     - `libs/files/esm/tes3datalayout.*` (openck_esm): data-driven
       (code, size) â†’ field table + LE decode/encode (floats via memcpy):
       DIAL/1 dialogType; INFO/12 dialogType + disposition + flags + rank
       + gender + pcRank; CELL/12 flags + gridX/Y; CELL/24 placed-ref
       pos/rot floats; LAND/LEVC/LEVI u32 flags; SNDG type; SOUN
       volume/minRange/maxRange; LTEX NUL-terminated texture path.
     - Layouts grounded in `test_tes3data` diagnostics against the real
       master: size histogram, per-lane ranges, INFO byte-0 == parent DIAL
       type 23,693/23,693, CELL FRMRâ†”24-byte-DATA pairing 2,538/2,538,
       INFO value sets (disposition â‰¤100 + journal indices, gender
       {0,1,255}, ranks 0-9/255). PGRD/12 deliberately undecoded (lane 3
       is not a point count; counts shadowing siblings are unsafe to
       expose) â€” pinned by test to stay on hex.
     - `Tes3Data_Component` decodes the mirrored occurrence into typed
       fields with per-field editor properties (plus a committing hex
       view); field edits re-encode into the raw bytes, so save/undo/hex
       follow. The component is occurrence-explicit (`recordCode` +
       `dataOccurrence`): multi-DATA CELLs expose the header occurrence,
       transforms stay raw. `Tes3Record::save` substitutes at that
       occurrence.
     - Tests: `testLayoutConformance` decodes + re-encodes all 347,143
       covered DATAs byte-exact (0 failures; only PGRD uncovered);
       `testSyntheticTypedDataEdit` (always runs): typed decode, property
       edit + u8 clamping, untouched-identical, undoable disposition/grid
       edits round-tripping positionally.
     Full Morrowind.esm round-trip still byte-identical; suite 131/131,
     zero-warning build, lint clean.
    TES3 Phase 2c final scope (closed below): specialised Morrowind
    record-family editors (the generic QtFormDialog path already opens every
    TES3 record with the typed DATA fields).

     **Status 2026-09-22 (specialised Morrowind editors â€” Phase 2c done):**
     done.
     - Object Window gains a Morrowind category tree in
       `ObjectWindowModel::initCategories` / `rebuildAllRecords`
       (Body/Levc/Levi/Lock/Pgrd/Prob/Repa/Sndg/Skil group additions);
       `editSelected` / `openRecordEditor` / `getFormComponentsForIndex`
       early-route every TES3 type through `getCollectionByType` +
       `resolveComponents` before the Starfield/NVSE switch, opening under
       a `T3:<code>` factory key so TES3 and TES4 codes never clobber each
       other.
     - `Data::tes3TypeForName` is table-driven; `Data::tes3MappedCodes()`
       enumerates all 41 mapped codes for factory registration.
     - New read-only `Tes3RecordDataWidget` (`T3:` factories in
       `ObjectWindowDialog::factoriesRegistered`) shows record code /
       editor id / form id / flags plus the raw-subrecord table.
     - `test_tes3recorddatawidget`: mapped-codes round-trip, null +
       synthetic widget fields, `T3:` factory key via `openOrFocus`.
     TES3 Phase 2c complete.

     **Status 2026-10-31 (resolved):** the 2026-10-08 regression is closed.
     `Data::continueLoading()` restores `reader->setCurrentRecordName(name)`
     after the master-continuation loop, so `Tes3Record::load` can identify the
     four-character record code and populate `Tes3Data_Component`. Verified:
     `test_tes3roundtrip` 6/6 passed (full 48,295-record Morrowind.esm load and
     byte-identical save), `test_tes3data` 9/9, and the Morrowind Cell View
     path in `test_mainwindow` 14/14.

---

## 4. Test infrastructure

1. **`OPENCK_DATA_DIR`** env var honored by all real-data tests (default
   `C:/XboxGames/Starfield/Content/Data`); skip cleanly when absent.

   **Status 2026-10-02:** every remaining real-data test now reads
   `OPENCK_DATA_DIR` (either as the directory itself or to derive
   `Starfield.esm`), and the two gaps - `test_bsaarchive`'s Btdx half and
   `test_editor_writeback`'s game-detection check - now skip with a
   missing-fixture message instead of failing when it is unset/bogus.
   Verified: a bogus `OPENCK_DATA_DIR` yields 6 passed / 0 failed / 2
   skipped and exit 0.

   Content install roots on this machine (verified 2026-10-02):
   - Starfield: `C:/XboxGames/Starfield/Content` and a Steam copy at
     `C:/Program Files (x86)/Steam/steamapps/common/Starfield/Data`
   - Skyrim Special Edition: `C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content`
   - Morrowind: `C:/XboxGames/The Elder Scrolls III- Morrowind (PC)/Content`
   - Oblivion GOTY (legacy): `F:/XboxGames/The Elder Scrolls IV- Oblivion (PC)/Content`
   - Oblivion Remastered: `D:/XboxGames/The Elder Scrolls IV- Oblivion Remastered/Content`
   - Fallout 4: `G:/New folder/Fallout 4/Content` (a second copy at `H:/New folder/Fallout 4/Content`)

   NOTE: an earlier version of this note claimed Skyrim/Fallout content was not
   present on the machine; that was wrong - the installs were in `C:/XboxGames`
   and `G:/H:\New folder`, outside the single `F:` root that was being checked.

    **Status 2026-09-08:** `editor.cpp` now checks `OPENCK_DATA_DIR` env var
    (takes priority over config file, before auto-detection). All real-data
    tests now read the env var with fallback to the hardcoded path.

    **Status 2026-09-13 (skip hardening):** 12 existence gates across 9
    real-data tests (`test_bsaarchive` x4, `test_xwmadecoder`,
    `test_starfieldesm` x2, `test_groundtruth`, `test_subrecord_roundtrip`,
    `test_worldspacerecord`, `test_pndrecord`, `test_btdterrain`,
    `test_hknpphysicssystem`) were converted from hard `QVERIFY` to `QSKIP`,
    so a data-less machine skips instead of failing â€” verified by running
    all 9 with a bogus `OPENCK_DATA_DIR` (exit 0, skips recorded) and again
    with real data (exit 0, passes). The `if (EXISTS hardcoded-path)` CMake
    guards for pndrecord/worldspacerecord/bsaarchive were replaced with
    unconditional registration since the tests now skip at runtime and honor
    the env var. Self-created-output checks (pluginio, loader save paths,
    nifanimation temps, ba2/bsa write round-trips) intentionally stay
    `QVERIFY`.
2. **Materialization matrix test** â€” index count vs. loaded count vs. warning
   count for every type from a full master load; assert warnings == 0 or an
   explicitly shrinking allowlist.

    **Status 2026-09-13:** Verified in place.
    `test_loader::testMaterializationMatrixZeroWarnings` loads Starfield.esm
    + Magnus.esm + Vvardenfell.esp, materializes every type present in the
    master index (per-type counts via `ensureTypeLoaded`, heap-validated per
    type with `HeapValidate` + `_CrtCheckMemory`), and asserts the reader
    warning list is empty afterwards. Passes in the suite (3.8M records).
3. **Per-type round-trip subrecord-diff tests** (the tool from Â§1.2) as part of
   the suite.

    **Status 2026-09-13:** Covered.
    `testSaveRoundTripSubrecordIdentical` (Vvardenfell.esp, 1374/1374 records,
    0 mismatches), `testSyntheticMultiTypeRoundTrip` (synthetic NPC_/GLOB/
    STAT/WRLD), and `test_tes3roundtrip` (full 48,295-record Morrowind.esm,
    byte-identical) are all registered QTest cases and green.
4. **Fake-data lint** â€” CI grep that fails on hardcoded game-content strings in
   `src/` so sample data comes from fixtures.

    **Status 2026-09-13:** Implemented.
    `tools/fakedata-lint.ps1` scans `src/**/*.cpp|hpp` for the regexes in
    `tools/fakedata-lint-patterns.txt` (placeholder text, hardcoded
    game-install roots, content proper nouns, sample-content markers) with
    per-hit excuses in `tools/fakedata-lint-allowlist.txt` (path + pattern +
    reason; currently 6 entries for legitimate tool-detection fallbacks).
    Verified both directions (clean on the 510-file baseline; fails on a
    planted violation, then removed). Wired into CI as the first step of
    `windows-build.yml`.
5. **API doc comments** (Doxygen) on the main public interfaces (`Data`,
   `NifPyFileWrapper`, `BlenderLauncher`, `ShortcutManager`).

    **Status 2026-09-13:** Verified present.
    `Data` (~995 doc lines), `BlenderLauncher`, `ShortcutManager` and
    `NifPyFileWrapper` (class + every public method/struct with
    `///`/`/** */` comments, params and returns) are all documented.
6. **Final build gate** â€” zero-warning clean build, all tests, memory-leak
   check, coverage target.

    **Status 2026-09-13:** Implemented as `tools/gate.ps1` (lint â†’ build
    `all_tests` failing on any MSVC warning outside `external/` â†’ full
    `ctest --output-on-failure`). Verified with a from-scratch Release
    rebuild into a separate build dir: the first clean build exposed 25,782
    warning lines, all fixed or justified â€”
    C4373 (~4.3k template-amplified diagnostics) fixed properly by dropping
    top-level `const` from three `Collection<T>` override declarations
    (`getId`/`replace`/`getRecord`) to match `BaseCollection` and the
    out-of-line definitions; C4714 (Qt-internal `__forceinline` noise)
    disabled project-wide with a comment, following the existing `/wd4100`
    precedent; 8 real diagnostics fixed (merged `#include` lines, unused
    locals, `int`â†’`quint32` casts, a shadowed `found`, `%d`â†’`%lld` for
    `qsizetype` printf args, `getenv`â†’`qEnvironmentVariable`). Rebuild is
    zero-warning; full `ctest` is 124/124. The same run caught a stale
    `all_tests` DEPENDS list (8 newer tests missing, 2 removed tests still
    listed) â€” now verified identical to the built set, which is also what
    CI's build step compiles.     Leak coverage comes from the in-suite
    `HeapValidate`/`_CrtCheckMemory` instrumentation in the matrix test.
    Coverage is verified working via `tools/coverage.ps1`: it builds the
    requested tests in a `RelWithDebInfo` directory (PDBs are required â€”
    the default Release build emits none), runs each under OpenCppCoverage,
    and prints per-test line rates from the Cobertura XML (verified:
    `test_opallist` 94.6%, `test_particlesimulation` 93.3%, including the
    script's auto-build path). OpenCppCoverage needs a one-time elevated
    install; `dotnet-coverage` cannot substitute (it attaches via the CLR
    profiling API, which never initializes in pure-native processes).
    Full-suite coverage is slow (instrumentation overhead on the real-data
    tests) â€” treat it as a nightly job, use `-Tests` for slices.
7. **CTest registration** for the 3 remaining non-QTest binaries
   (`dumpesm`, `scanbtd`, `meshprobe`).

    **Status 2026-09-13:** Done.
    All three exit 0 with no arguments (usage / "no such dir" / "open
    failed"), so they are registered via `openck_add_test` with no fixture
    dependency. `ctest -N` lists 124 tests; the full run is 100% green.

---

## 5. Code-quality debt (verified still open)

1. `Data::createNewRecord` brute-forces FormID allocation (re-scans
   `allCollections()` per candidate); cache the used-FormID set.

   **Status 2026-09-07:** Added `mNextLocalId` counter that persists across
   calls, so subsequent allocations skip already-scanned IDs. Counter resets
   on `removeRecord`. Build + 108 tests pass.
2. Editor `saveRecord()` paths that validate **after** mutating the record
   (partial mutation on validation failure) â€” validate first, commit via a
   temp copy.

   **Status 2026-09-07:** Audit of all 29 editors with ColumnValidator
   confirmed none exhibit this bug. All follow the correct pattern:
   validate â†’ then mutate. Stat/tree editors use a probe copy inside
   `validate()` â€” safe.
 3. `LandscapeEditCommand` rewrites the full heightmap per brush stroke and
    stores unused params â€” implement partial updates or drop the params.

    **Status 2026-09-08:** Implemented partial updates. `LandscapeEditCommand`
    now stores only the dirty bounding-box region (x, y, width, height +
    per-region data) instead of two full heightmaps. `LandscapeEditor` tracks
    `strokeDirtyRect` during brush strokes and extracts only that region on
    mouse release. Full-heightmap operations (paste, import R32) still use
    the full region (0, 0, terrainSize, terrainSize). Memory per undo entry
    dropped from 2Ã—NÂ² floats to 2Ã—(region) floats.
4. `Logger` singleton is not thread-safe before init and never restores the
   Qt message handler â€” guard + restore.

   **Status 2026-09-07:** Logger already uses `QRecursiveMutex` on all public
   methods and has a `m_preInitBuffer` that queues messages before `init()`.
   No Qt message handler is installed (no restore needed). Already addressed.
 5. CMake: no install targets, Qt6 path hardcoded, a couple of missing
    component deps for Qt5.

    **Status 2026-09-08:** Install targets already existed (lines 1313+).
    Qt6 auto-detection fixed: replaced the hardcoded `6.7.x` list with a
    `file(GLOB "C:/Qt/6.*")` + `msvc*` ABI glob, sorted descending so the
    newest version wins. Verified it finds `C:/Qt/6.5.3/msvc2019_64` on
    this machine. Qt5 deps not relevant (project is Qt6-only).
6. 7 remaining `const_cast` call sites in `src/` â€” add proper mutable getters.

    **Status 2026-09-07:** Fixed 4 of 7 sites:
    - `landscapeeditor.cpp`: 2 sites â€” removed unnecessary casts (mutable
      getters already exist for `getLandCollection()`/`getCellCollection()`).
    - `objectwindowdialog.cpp`: 2 sites â€” changed `const auto&` to `auto&`
      for `getRefrCollection()`, removed casts.
    - Remaining 3: `nodegraphwidget.cpp` (intentional â€” graph API only
      exposes const nodes), `data.cpp` x2 (standard
      const-delegates-to-non-const pattern). All safe, no fix needed.

    **Status 2026-09-13 (re-audit):** a 4th site had appeared since the
    audit â€” `mainwindow.cpp` (`const_cast<FilePaths&>(mData->getPaths())`
    in the Convert-to-ESL flow). Fixed properly per the item: added a
    non-const `Data::getPaths()` overload and dropped the cast. Verified
    the other Â§5 claims still hold (`mNextLocalId` persists/resets;
    `strokeDirtyRect` partial updates; logger mutex + pre-init buffer with
    no message-handler install; install targets + Qt GLOB; stat/glob
    editors validate-before-mutate; no real TODO/FIXME â€” the hits are
    `toDouble` and the `XXXX` subrecord name; no `.bak` files, only
    vendored Blender binaries under `external/`). Full build + 124/124
    green.
 7. Dead-code sweep: unused stubs, duplicate enums, `Q_UNUSED` params, commented
     blocks, `catch(...)` sites.

     **Status 2026-09-08:** Audited. No commented-out blocks, no TODO/FIXME
     markers, no truly dead functions. All 55 `Q_UNUSED` sites are in Qt
     virtual overrides (parameter required by signature â€” correct pattern).
     Both `catch(...)` blocks are top-level safety nets in `main.cpp` and
     `crashhandler.cpp` (legitimate). Nothing to remove.

     **Status 2026-09-13 (file-level re-audit):** the 09-08 audit covered
     functions, not files â€” 12 source files were uncompiled AND unreferenced
     (verified: absent from every CMakeLists, no `#include`, no symbol use,
     no `.ui`/docs references) and are now deleted: `genericrecordeditor.*`
     (save path never validated, nothing opens it), `globeditor.*`
     (superseded by `globvar_editor` + the water-editor GLOB flow),
     `npcvalidator.cpp`/`questvalidator.cpp`/`weaponvalidator.cpp` (hazardous
     out-of-line duplicates of the header-inline implementations â€” compiling
     them would break the link; headers stay), `nifviewport.*` (first-gen
     viewport superseded by `NifViewportWidget`), `worldviewwidget.*`
     (~42 KB, unreferenced), `mainwindow_construction.cpp` (10-line orphaned
     constructor fragment). The `catch(...)` claim needed one correction:
     `crashhandler.cpp` was never compiled and `installCrashHandlers()` never
     called, so the documented crash reporter was dormant â€” it is now wired
     up (`openck_files` target, called from `main()` after logger init) with
     two latent bugs fixed (missing `<csignal>`, duplicate
     `EXCEPTION_ACCESS_VIOLATION` case) and covered by `test_crashhandler`
     (5/5: install, stack trace, crash bundle). Full build + 125/125 green.
 8. Stale `.bak` files and `external/vorbis` build outputs clutter the tree â€”
    add a cleanup rule + gitignore.

    **Status 2026-09-08:** No `.bak` files or build outputs found in the
    tree. Already clean.

---

## 6. Intentionally closed â€” do NOT re-add

- **Cell-transitions editing** â€” the TES4 format stores no cell-connection
  data; the editor is honestly read-only.
- **SCEN PHDA binary encoding** â€” no shipped game has a PHDA subrecord.
- **Top-level `CCT_` record** â€” does not exist in the real format; creature
  attach points are `ap_CCT_*` EDID markers.
- **Flat mirror fields** (`containerItems`, `keywords`, `spells`) â€” kept
  intentionally for back-compat; audited.
- **VC server preferences field** â€” removed intentionally.
- **Subrecord spelling conversions** (BYDTâ†’ATTR etc.) â€” fixed; components now
  re-emit the exact spelling they loaded.
- **Deferred-master synchronous expansion** â€” replaced by time-sliced
  materialization; the fetchMore model-reset crash cannot recur.
- **"REFR materialization heap corruption (0xC0000374)"** â€” the 2026-08-25
  entry below attributed it to a registry page-heap configuration, but on
  2026-09-03 the crash reproduced deterministically at the REFR transition
  (exit 0xC0000374 in both Debug and Release on the restored tree) and was
  fixed by guarding the `BGSRefData_Component` fixed-width subrecord reads
  to consume only declared bytes (see Â§1.1 status 2026-09-03): it was a real
  parser over-read after all. The 08-25 "non-reproducible" verdict is
  superseded; the page-heap/VEH/`_CrtCheckMemory` instrumentation in
  `test_loader.cpp` stays as the detector kit. Debug full-matrix runs that
  die near 300s are the QTest function timeout + teardown race, not this
  bug. Machine-local note: HKLM IFEO `test_loader.exe` held inert values
  (`GlobalFlag=0x10000000` enables nothing) â€” removed 2026-09-04 via
  elevated cleanup; the `phcanary.exe` key was already absent.

---

## 7. How to verify progress

- `cmake --build build --config Release` clean.
- All `test_*.exe` in `build/bin/Release/` exit 0 (currently 134, excluding
  the standalone `test_subrecord_diff` CLI). `test_subrecord_diff.exe` is a
  CLI diff tool, not a test: exit 2 means "usage error" when run without its
  two file arguments, by design â€” exclude it from the glob.
- `openck --cli info <SeydaNeen.esp>` exits 0.
- `docs/record_formats.md` warning rows trend to zero.
- `tools/gen_record_audit.ps1` regenerates `docs/record_formats.md`.

---

## 8. Phase 5 â€” in-viewport 3D playback (scoped from the code, 2026-09-13)

The Â§3.2/Â§3.5 "Phase 5 scope" notes understated what is already wired.
Verified by reading `NifViewportWidget` + `NifAnimationState` (no new code â€”
this section is documentation of findings, per the Â§3 review).

**Already working end-to-end:**
- Animation: `NifAnimationState`'s QTimer ticks â†’ `timeChanged` â†’ timeline
  slider/label update + `glWidget->update()` â†’ `renderMesh()` calls
  `applyAnimationFrame()` whenever playing â†’ node cumulative transforms are
  recomputed with animation overrides â†’ rest-pose vertices (`restVertices` /
  `restNormals`) are deformed on CPU with normal-matrix correction â†’
  `m_meshDirty` triggers VBO re-upload. Rigid/prop animation plays.
- Particles: `initParticleSystems()` parses the NIF's effects and shows the
  toolbar, play/pause/stop drive `ParticleSystem`'s timer,
  `ParticleRenderer::render` runs inside `renderMesh()`, and
  `ParticleSystem::updated` â†’ `glWidget->update()` closes the repaint loop.
  The simulation math is unit-tested (`test_particlesimulation`) after the
  `ParticleSimulation` extraction, which kept the viewport path intact.

**The actual remaining gaps (this is the Phase 5 work):**
1. **Per-vertex skinning â€” DONE 2026-09-14 (CPU).** `NifSkinInstance` /
   `NifSkinData` dialect blocks (`libs/files/esm/nifrecord.*`) parse and
   round-trip; `extractGeometry` links instances to shapes (bone refs
   resolved to scene nodes, out-of-range data warned and skipped);
   `applyAnimationFrame` blends skinned shapes through a shared GUI-free
   core (`libs/files/nif/nifskinning.*`: `v' = OwnerWorld * Î£ wÂ·(BoneWorldÂ·
   BindInverse)Â·v`, per-vertex weight normalization, unweighted fallback to
   rigid) â€” single-bone weight-1.0 reproduces the rigid path exactly.
   `test_nifskinning` 15/15 (blend math, block codec, synthetic file loadâ†’
   link, playback composition, real-file canary). The work also fixed two
   latent loader bugs the tests exposed: `NiTriShapeData` misdispatched as
   `NiTriShape` (prefix match order), and a zero-progress infinite loop in
   `parseAllBlocks` on non-dialect input (now breaks cleanly). GPU skinning
   landed 2026-09-21 (see Â§8.3).
2. **Quaternion-correct interpolation â€” DONE 2026-09-14.** `AnimKeyframe`
   / `TransformKeyframe` carry `qw..qz` + `hasQuat` alongside the Euler
   angles; `interpolateChannel` slerps when both endpoints have quats
   (Euler derived from the result for legacy consumers) and keeps Euler
   lerp otherwise; the viewport imports quats from keyframe controllers
   and renders rotation straight from quat matrices; the blend path uses
   stored quats; JSON/XML persist quats when present (old files keep the
   Euler path). `test_nifanimation` 11/11, incl. the 350Â°â†’âˆ’5Â° short-path
   proof (Euler lerp would sit at 175Â°).
 3. **Verification gate on real assets â€” HEADLESS COMPLETE; DISPLAY
    CONFIRMATION OUTSTANDING (2026-09-22).** The Gamebryo 20.2.0.7 block
    reader is now in the tree
    (`libs/files/nif/nifparser.cpp`, `Gamebryo::` section; `NifParser::load`
    routes by magic, dialect path untouched). It strictly parses the real
    header (magic line, version dword, BS172 `BSStreamHeader` with
    byte-length `ExportString` tail, type table, per-block size table,
    string table, footer â€” validated byte-exact in Python against all 255
    loose shipped NIFs), dispatches blocks by type index with exact
    seek-by-size (unknown blocks skipped, never guessed), builds `NiNode`
    hierarchies with string-table names and child refs, and decodes the
    Starfield `BSGeometry` shell (bounds, box, skin/shader/alpha refs, 4
    mesh slots) from NifSkope's `#STF#` definitions. Layouts that were
    guessed wrong first (FO4 `BSTriShape` inline vertices) were corrected
    against real bytes: shipped statics carry **external `.mesh` paths**
    (meshes live in BA2s), recorded on the parser via
    `NifParser::externalMeshRefs()`. `testRealNifSurvey` flipped: 8/8
    shipped files load with 66 named nodes + 205 external mesh refs and 0
    local verts. **Vertices 2026-09-15:** the external paths resolve â€”
    NIF mesh path + `geometries/` prefix + `.mesh` suffix addresses
    Meshes01.ba2 directly (320,483 files; verified by extraction), and
    `Nif::parseBsMeshData` decodes the `.mesh` stream (scaled ShortVector3
    verts, half UVs, BGRA colors, packed normals/tangents, weights, LODs,
    meshlets, cull â€” exact full-buffer consumption). `testExternalMeshData`
    proves it on a shipped mesh (16 verts, 8 tris, valid indices). New
    diagnostic `test_meshresolve` finds/extracts BA2 entries by path.
    Debugging footnote: `QDataStream::operator>>(float&)` was observed
    consuming 8 bytes (not 4) in this build â€” the mesh parser reads float
    bits as u32 + memcpy (see AGENTS.md gotchas).
    **Auto-resolution 2026-09-16:** `Nif::MeshArchiveResolver`
    (`nifparser.*`, process-wide BA2 cache) maps NIF mesh paths to mesh
    BA2 entries â€” hash form `h1\h2` and full `Geometries\h1\h2[.mesh]`
    address `geometries/h1/h2.mesh` directly; name-style paths
    (`SomeFolder\SomeMesh`) match no shipped archive entry anywhere and
    stay unresolved by design (no substring guessing). Resolved meshes
    decode into synthetic data blocks so `extractGeometry` yields real
    shapes: the survey now reports 53,715 verts over the 8 files
    (`totalVerts > 0` replaces the old `== 0` tripwire). Vertex units
    settled empirically: meters = int16 Ã— vertexScale / 65536 (bound
    sphere/box ratios exact on 6 axes across 2 scales). `Ba2Archive`
    gained `extractToBytes` (backing `extract()`); `totalVertexCount` /
    `shapeCount` now recurse the whole tree (they previously counted the
    root only â€” the tree was always fully populated).
    **Skinned meshes 2026-09-16:** Starfield does not use NiSkin â€” faces
    use `BSSkin::Instance` + `BSSkin::BoneData` + `SkinAttach` triplets
    (positional: geometry, extras, attach, instance, bonedata; a
    `BSClothExtraData` may sit between attach and instance; the geometry's
    skin ref points at its instance directly). Layouts validated across
    15 triplets in 2 shipped face NIFs: attach = u32 unk(4) + names;
    instance = target/bonedata/n + i32(-1) + 16 raw bytes per bone;
    bonedata = count + per-bone 4Ã—4 matrix + scale float (~1.0).
    `BSFaceGenNiNode` roots parse as `NiNode` + 2 tail bytes. Bone names
    link onto `TriShape.skinBones` (nodes null, weights empty â€” rigid
    fallback preserved); `testFaceSkinBlocks` proves it on a shipped face
    (10 shapes, 10 skinned, 129 named bones, 53,444 verts).
    **Per-vertex weights 2026-09-21:** the `.mesh` weight stream is no
    longer dropped. `NifTriShapeData` now carries
    `skinWeightsPerVertex` + parallel `skinBoneIndices`/`skinBoneWeights`
    (the synthetic block the external-mesh resolver builds), and the
    BSSkin triplet link converts them into `TriShape::skinWeights`
    (`weight = weightRaw / 65535`, zero-weight slots skipped). The bone
    index is **attach-local**: across all 10 shipped face shapes
    `maxBone == attachBones - 1` exactly (2â†’1, 14â†’13, 50â†’49, 54â†’53, â€¦),
    and `BSSkin::Instance` bone count == attach name count, so the mesh
    index addresses `skinBones[i]` directly. `testFaceSkinBlocks` now
    asserts 10/10 shapes weighted, 223,584 weights, every bone/vertex
    index in range, per-vertex weights partitioning to 1.0, and a
    bind-pose blend (identity palettes â€” the exact viewport state when no
    animated skeleton is present) reproducing the rest pose vertex- and
    normal-exact through `Nif::blendSkinnedLocal`. The viewport already
    degrades to rigid when `boneNode` is null, so this changes no
    rendering until a skeleton resolves. The `BSSkin::Instance` 16-byte
    per-bone payload is **not** topology: only 5 distinct values across
    the 50-bone head (bit patterns = 1.0f, 0, -1, and a small int),
    matching the earlier 76-bone observation â€” kept raw, not interpreted.
    **Current residual (2026-09-22):** the 16-byte per-bone payload remains
    intentionally raw. Skeleton resolution, bind-pose and deformation tests,
    CPU/GPU animated blend, and headless particle playback wiring are complete.
    The remaining work is display-dependent manual Play-confirm on a skinned
    animated mesh and a particle mesh, plus visual confirmation of the GPU
    shader. The `.ffxanim` FaceFX data source remains unsupported by design;
    it is middleware runtime work, not a file-format parser gap.

    **Skeleton resolution 2026-09-21:** the skeleton asset is shipped in
    `Starfield - Meshes01.ba2` as `meshes/actors/<race>/characterassets/
    skeleton.nif` (+ `_facebones` variant; e.g. `human/characterassets/
    female/skeleton_facebones.nif`). `NifParser::load(path, skeletonPath)`
    / `attachSkeleton()` loads it, merges its node tree under the main
    root (so the viewport's rest-pose walk captures bind inverses) and
    resolves BSSkin bone names to nodes. All 50 face-bone names in the
    shipped female facegeom match the skeleton exactly. `testSkeletonProbe`
    now loads the face + skeleton, asserts every head bone resolves, that
    the bind-pose blend reproduces rest, and that translating the
    most-weighted bone deforms exactly the vertices weighted to it or its
    subtree (and no others) â€” real Starfield skinning, headlessly. Note the
    *animation* stream is a separate undocumented format (`.ffxanim` in
    `Starfield - FaceAnimation0*.ba2`), so animated playback still needs
    that decoder.

    **GPU skinning 2026-09-21:** the viewport vertex shader now supports
    `uSkinned` + `uBones[128]` with per-vertex 8-slot bone index/weight
    attributes (locations 4â€“7, 28 floats/vertex); skinned shapes upload
    rest vertices and let the shader blend `Î£ wÂ·(ownerÂ·boneWorldÂ·
    bindInverse)`, while rigid shapes keep the CPU path and `uSkinned`
    false. `Nif::packGpuSkinInfluences` (GUI-free, in `nifskinning.*`)
    packs and normalizes influences; `testGpuSkinPacking` /
    `testGpuSkinMatchesCpu` pin the packing (normalization, 8-slot cap,
    out-of-range rejection) and that the GPU sum matches the CPU blend.
    Shapes over the 128-bone budget or without bones fall back to CPU.
    `setGpuSkinningEnabled()` toggles it (forces a VBO rebuild). The shader
    itself needs a display to confirm visually.

    **Face animation (`__ffx`) 2026-09-21 â€” investigated, out of scope.**
    Shipped face motion is not in the NIF: it is FaceFX middleware data.
     `Starfield - FaceAnimation0*.ba2` holds `*.ffxanim` (76,659 entries in
     vol. 01) carrying `__ffx\0` + version + u32 size + 20-byte id (last 8
     bytes constant) + u32 record count, then `count` **12-byte records**
     (`f32 value` + 4A-u16; ~94 distinct channel ids, sparsely interleaved by
     time). The actor file seen on disk (`StarfieldHumanFemale.facefx`,
     StarfieldHumanMale.facefx) carries only **8 in-name refs** at
     typeVersion-2171 (`lowerLipPuff`, `Eye Yaw`, `c_squintR_cheekRaiserR`,
     `c_eyeLeft_eyeClosedR`, `browLowererL/R`, `c_eyeDown_eyeClosedL`,
     `R_Eye`), so the four u16 fields of a record cannot be a direct
     slot into the actor's name table: the binding lives in the actor's
     compiled behavior graph that merges these controls with the runtime
     speech-driving comms, not a single flat map. A binary-level decoding
     of those four fields against random buses offers no more structure
     than the sum of its parts (the four are `0 0 i t3` for one
     alternating channel and `94 3 (u16)65528 t3` for the other observed
     on a 24944-byte announcer.detonation clip) - no face-bone names in the
     record body and no per-channel label. Settled. Therefore the runtime
     target stays out-of-scope; FFX face anim needs that middleware.

     **`.facefx` partial parser 2026-09-22:** `libs/files/facefx/facefxactor.*`
     decodes the container framing (header magic/version, typed object
     stream, node-name table) and rejects anything it does not recognize
     rather than guessing; `test_facefxactor` covers the four actors under
     `Content/Tools/FaceFX/` (plus a real-data gate via
     `OPENCK_TEST_FACEFX_DIR`). Deeper `FxCompiledFaceGraph` evaluation
     remains out of scope with the runtime reimplementation above.

     **`.ffxanim` container parse 2026-10-02 â€” DONE:** `libs/files/facefx/facefxanim.*`
     decodes the `.ffxanim` blob structurally: magic `__ffx\0`, a u16
     format word, u32 size (checked against the file), a 20-byte entry id
     (last 8 bytes observed constant per entry type), u32 record count,
     then `count` 12-byte records
     `{ f32 channelValue, u16 field0..field3 }`.
     `test_facefxanim` (7/7 pass) validates that 36 + count*12 == size on
     synthetic payloads and on five real entries extracted from
     `Starfield - FaceAnimation01.ba2`, with no slack. The four u16 fields
     are stored raw because their semantics are still unpinned: the
     sample shows one value alternating with a fixed template pair per
     channel (`{0,0,i,time}` vs `{94,3,65528,time}`), but the mapping to
     bone tracks needs the actor graph. A FaceFX runtime remains out of
     scope; what now exists is a strict container reader that stops
     drift at the parse boundary instead of letting telemetry through.

## 9. Series items â€” Creation Kit parity audit

**Audit date:** 2026-09-25. This section records nine concrete series of
remaining work, followed by additional gaps found by inspecting the local
Starfield/Creation Kit installation. The audit is read-only: no game assets,
DLLs, source code, or proprietary text are copied into OpenCK.

**Local evidence inspected:** the Steam installation at
`C:\\Program Files (x86)\\Steam\\steamapps\\common\\Starfield` (including
`CreationKit.exe`, `Tools`, `Data`, editor assets, and Qt5 runtime files), the
alternate CK/game root at `C:\\XboxGames\\Starfield\\Content`, and the deployed
Vortex staging directory. The CK installation exposes Qt5 Core, Gui, Network,
OpenGL, SQL, Svg, Widgets, Qt Advanced Docking, platform plugins, and style
plugins. OpenCK uses Qt6 and its own vendored ADS build; it must not copy or
redistribute the CK's Qt deployment. Any compatibility work must use public Qt
APIs or remain inside OpenCK's existing Qt6/ADS implementation.

### Series 1 â€” Transactional generic Object Window editing

**Priority: P0 correctness.** `ObjectWindowDialog::editSelected()` passes live
record components into dialogs, while `QtFormDialogManager::openOrFocus()` has
no original snapshot, commit callback, collection/index binding, or undo
transaction. `FormComponentWidget::apply()` is effectively a no-op, and
`Document` cannot detect an in-place base-record mutation that never enters the
undo stack.

Replace this with a working-copy edit session: clone the record/components,
bind the dialog to the copy, validate and compare on OK, push
`EditRecordCommand` only after a successful commit, and discard on Cancel or
close. **Status 2026-09-26 â€” done.** `RecordEditSession`
(`src/view/window/recordeditsession.hpp`) owns a working copy
of the whole record. The dialog's property grid and any custom data widget edit
*that* copy, so only `commit()` writes the live record and it always goes through
the document's undo stack; `discard()` drops the copy, and `QtFormDialog::reject()`
calls it so both Cancel and closing the window discard. Because the copy is a
whole record rather than just its components, a widget writing plain fields is
covered for free â€” no per-widget snapshot logic. `HasFormComponents<T>` gates
which types expose working components. Custom data widgets implement
`FormDataWidget` (`src/view/widgets/formdatawidget.hpp`) for `loadSession()`,
`validateSession()` and `applySession()`; a failing `validateSession()` blocks
the commit and shows the reason.

Every edit route now builds a session, so no production path hands a dialog the
live record: the 40-odd `openTransactionalForm<T>()` call sites, the Morrowind
branch and the generic non-Morrowind branch of `ObjectWindowDialog::editSelected()`,
the Object Window's post-create dialog in `MainWindow`, and both Search dialog
routes. The Morrowind and fallback branches only hold a `BaseCollection`, so
`resolveEditSession()` builds the typed session for them from the same
record-type list `resolveComponents()` uses. `test_recordeditsession` pins that a
pending edit touches neither components nor plain fields nor the record's state,
that discard leaves everything alone, that commit writes both kinds of change as
one undo entry, and that commit is idempotent.

This supersedes the previous revision's `EditComponentsCommand` and
`BaseRecord::activeComponents()`, which existed only to give the Morrowind route
a type-erased path; the session is strictly stronger, so both were removed rather
than left as dead code.

**Series 1 is now done.** The full-record session is described above. The last
piece was the custom data widgets themselves: of the 16 `*DataWidget`
implementations, only `InfoDataWidget`, `QuestDataWidget` and `WorldspaceDataWidget`
ever wrote to the record, so the other 13 read the record into controls and threw
the user's edits away. All 12 of those now implement `FormDataWidget` â€”
`loadSession()` repopulates the controls from the session's working record,
`validateSession()` rejects malformed FormIDs with a message naming the offending
row, and `applySession()` writes the controls back into the working record.
`Tes3RecordDataWidget` is deliberately still read-only, as documented on the
class. Controls are found by `objectName` in the session methods, matching the
convention `Tes3RecordDataWidget` already used.

Fixing this surfaced two silent-truncation bugs of the same family Series 2 dealt
with, where a spin box range did not match the field it fed:

- `HazdRecord.limit`, `.target` and `.flags` are `quint8`, but the spin boxes
  allowed `INT_MAX`, so any value above 255 was silently truncated. Capped at 255.
- `CellRecord.cellX`/`.cellY` are `quint32`, but the spin boxes accepted
  -99999..99999, so a negative coordinate became a huge unsigned value. Interior
  cell coordinates are non-negative, so the range is now 0..99999.

`test_recorddatawidgets` drives all 12 the way the dialog does â€” construct with the
working record, edit a control, validate, apply â€” and checks the value reached the
record through `commit()` and came back through `undo()`, that untouched fields
survive, that a refused FormID writes nothing, and that every widget is actually
discovered as a `FormDataWidget` (a silent failure to derive from the interface
would otherwise make a widget stop being applied). Its hex parsing is pinned
separately. Checked with a negative control to confirm the assertions bite.

One maintenance hazard left in place: `QtFormDialogManager::openOrFocus()` still
has the legacy overload that takes a live `recordPtr`, which is exactly the trap
this series existed to close. It is kept for dialogs with no record to edit, is
commented as a footgun in the header, and nothing in production calls it. It
should be deleted once no caller needs it.

### Series 2 â€” Width-correct component property bindings

**Priority: P0 memory safety.** `IntEditorProperty` and `EnumEditorProperty`
write 32-bit values through pointers, while several tier-3 components expose
`quint8`, `qint8`, `quint16`, and `qint16` members by casting them to
32-bit pointers. Editing these properties can overwrite adjacent bytes.
Existing tier-3 tests cover clone/copy/equality but do not call the generated
editor properties.

Add typed 8/16/32-bit properties or callback-based accessors, retain range
metadata, and add canary-neighbor tests for every generated binding. No
property may reinterpret a narrow record field as a wider integer. **Status
2026-09-25 â€” done.** `IntegerEditorProperty` now provides a common clamped UI
contract for signed/unsigned 8/16/32-bit values, `UInt8EnumEditorProperty`
preserves the AI enum editor, and all Tier 3 ACBS/AIDT bindings use typed
fields. Regression checks verify neighboring fields remain unchanged; the full
134-test CTest suite and `tools/fakedata-lint.ps1` pass.

### Series 3 â€” Real CELL child references

**Priority: P0 save integrity.** `CellReferenceEditor` treats embedded raw
`REFR` subrecords as children and `CellEditor::openReferences()` writes them
back into `CellRecord::rawSubRecords`. The actual model and save path already
represent placed references as separate records under CELL children GRUPs via
`Data::childrenOfCell()` and `Data::setRefrParentCell()`.

Remove the embedded-record path. Populate the editor from real `RefrRecord`
children, create/remove actual child records, allocate FormIDs, and batch the
collection, parent index, and child-group changes through one undo command.
Acceptance requires a synthetic CELL/REFR save-reload and undo/redo test. **Status
2026-09-25 â€” done.** `CellReferenceEditor` now edits a working list sourced from
real `RefrRecord` children. `CellEditor` allocates FormIDs, inserts/removes typed
REFR records, updates parent/order indexes through one `MacroCommand`, and
removes legacy embedded REFR subrecords before the outer cell commit. Synthetic
coverage verifies add/remove, save/reload, and undo/redo.

### Series 4 â€” New-plugin and new-record workflow

**Priority: P1 authoring viability.** The user guide describes game/master
selection for new plugins, but the actual new-plugin dialog only supplies a
filename and empty content-file list. The Object Window Add path is limited,
the NPC/RACE/CLAS/FACT creation path is hard-coded and bypasses the normal
add command, and some paste paths create records with FormID zero.

Add a new-plugin wizard for game, active master order, plugin/light type,
author, and next local FormID. Add a table-driven blank-record factory for
Object Window categories with defaults and required components, and route all
creation through `AddRecordCommand` with valid ID allocation. Synthetic tests
must cover header masters, game detection, local IDs, save/reload, and undo.
**Status 2026-09-26 â€” done.** The new-plugin flow collects game, active master
order, plugin/light type, author, and next local FormID; configured headers save
and reload correctly. `BlankRecordFactory` plus `AddRecordCommand` now covers
every record type in the shared list rather than a hand-written switch naming
six, so Add Record is available across the Object Window instead of only for
GLOB, GMST, NPC_, RACE, CLAS and FACT.

The factory dispatches by `dynamic_cast` over `componentrecordtypes.hpp` rather
than a `switch` on `CkId::Type`, which is the same hand-maintained-table shape
that made Paste lossy: a new record type had to be remembered in a second place
and every other category reported "not supported yet". Two compile-time traits
decide eligibility, so a type that cannot be blanked is skipped at compile time
instead of breaking the build, and `initComponents()` is optional because global
variables and game settings sit outside the component architecture. The
implementation moved from the header into a .cpp because the record-type list
needs every record header in scope.

`test_blankrecordfactory` covers the original six plus thirteen more types
(WEAP, ARMO, SPEL, ALCH, INGR, AMMO, BOOK, ACTI, QUST, DIAL, SOUN, WTHR, PACK),
that a blank record is `State_ModifiedOnly` and correctly stamped, that two
blanks of the same type are independent, that a component-based blank carries a
usable component set rather than an empty form grid, and that it survives
`AddRecordCommand` and undo.


Paste is now a single generic path. `ObjectWindowDialog::pasteRecord()` used to
run about thirty hand-written per-type branches that rebuilt a record field by
field from a `QJsonObject` clipboard â€” copying only the fields each branch
happened to list â€” and then added it through a type-specific `mData->addXxx()`
that never entered the undo stack. The branch list could not keep up with the
record types, and a paste could not be undone. `recordpaste.cpp` now deep-copies
the source record, stamps the new editor ID and FormID, marks it
`State_ModifiedOnly` so it does not inherit the source's flags, and pushes
`AddRecordCommand`. The whole `FormComponents` set travels, which the JSON map
could not carry, and roughly 550 lines of per-type branches are gone.

The record-type list is now a shared macro (`componentrecordtypes.hpp`) used by
both the resolver and the paste path, so the two cannot drift apart. The
clipboard records the source record's index rather than a collection pointer,
which cannot dangle; the collection is re-resolved from the type at paste time.

`test_recordpaste` covers that every field and the component set travel, that the
copy is independent of its source, that the copy is marked modified-only, that
out-of-range indexes are rejected, that the add is undoable and redoable, and
that it fails cleanly without an undo stack or table model. NPC_, RACE, SOUN and
WTHR are all exercised.

**Known simplification:** paste copies the record as it stands at paste time
rather than as it stood at copy time, so editing the source in between changes
what is pasted, and deleting it makes paste fail with a message. The real CK's
clipboard holds a snapshot. Making the clipboard carry a deep copy would need a
type-erased snapshot in the static clipboard, which is straightforward but was
not needed for the undo fix.

### Series 5 â€” Record-specific tabs and real form pickers

**Priority: P1 workflow parity.** Several custom data widgets create controls
without signal/commit paths, including NPC, CREA, FACT, CLAS, and PACK;
`RaceDataWidget` edits only a local list; container/keyword/spell tables do not
consistently commit their vectors; FormID controls are raw hexadecimal text;
and a SCEN factory is overwritten by a read-only table factory.

Build a `FormPickerWidget` backed by a form index with type filtering, search,
duplicate detection, and navigation. Give every custom widget load/validate/
apply behavior and table models with undoable commits. Remove the overwritten
SCEN registration or implement a persisted editor. Add offscreen Qt tests for
each widget and picker workflow. **Status 2026-09-26 â€” widgets done; the
overwritten SCEN registration removed.**

`FormPickerWidget` provides indexed search, type filtering, duplicate FormID
detection, previous/next navigation, and is used by component FormID properties
and CELL reference base-object editing. The twelve read-only record widgets now
have full load/validate/apply sessions (see Series 1).

SCEN had two registrations, and because `registerFactory()` assigned into a hash
the second silently discarded the first. The survivor was a `RawSubrecordWidget`
showing the raw PHDA subrecords, so the source contained a `SceneTimelineWidget`
that could never be reached â€” and that widget only ever edited a
`QVector<ScenePhase>` it allocated itself, never reading the record or writing
back, so wiring it up as-is would have looked editable and discarded every
change. The dead registration is removed and SCEN now has one deliberate
read-only view. `registerFactory()` also logs a warning when it replaces an
existing factory, so this cannot fail quietly again, and a test pins that the
second registration wins while the discarded factory is never called.

`SceneTimelineWidget` and `ScenePhaseModel` are left in place with their own
tests (`test_scenetimeline`, `test_scenephasemodel`) â€” they are working,
tested components awaiting a persisted scene editor, not dead code.

**The heavyweight real-data tests were failing on QTest's watchdog, not a
memory bug â€” fixed 2026-09-26.** `test_structuredfidelity` and `test_loader`
were intermittently reported as failing with `0xc0000409`, which reads exactly
like a stack buffer overrun and sent me looking for an out-of-bounds access in
the hand-rolled subrecord walkers. That diagnosis was **wrong**. The real cause,
visible once the failing run's output was kept instead of discarded, is:

```
QFATAL : Test function timed out
```

QTest kills a test function that exceeds five minutes and reports it as a fatal
error with exit code `0xC0000409`. `test_structuredfidelity` streams 1.2 GB and
builds a 3.49-million-entry index, and its runtime swings enormously with
disk-cache warmth: across ten runs it took 93 s, 97 s, 107 s, 121 s, 220 s,
291 s, **491 s**, 400 s, 312 s and 291 s. It therefore lands on either side of
the 300 s boundary from run to run, which is why it looked intermittent and why
the first investigation blamed the wrong thing. A store-eviction hypothesis had
already been tested and disproved earlier.

`openck_add_heavy_test()` now registers data-heavy tests with
`QTEST_FUNCTION_TIMEOUT` and a matching CTest `TIMEOUT`, so a correct run cannot
be failed by a cold or warm cache. Ten consecutive runs of
`test_structuredfidelity` then passed 10/10, including the 491 s one that the
old limit would have killed. Note that the old limit was not merely
inconvenient: without this change roughly one run in six failed on an unchanged
tree, so a "green suite" claim previously meant little.

The lesson worth keeping: check the *test output* of a failing run before
inferring a cause from its exit code. `0xC0000409` is a timeout here, and the
`strncpy`/`_chkstk` frames in the stack were the watchdog's own stack, not the
fault.

**Still open:** a persisted SCEN editor â€” and it is blocked on evidence, not
effort. The phase timeline is held in `ScenePhaseModel` and rendered by
`SceneTimelineWidget` (both with passing tests), but the phases have to live in
the PHDA subrecord, whose layout is unverified. A byte scan of `Skyrim.esm`,
`Dawnguard.esm`, `Dragonborn.esm` and `HearthFires.esm` â€” 329 MB containing
**9,143 SCEN records â€” found zero PHDA subrecords.** The base game ships no phase
data, Oblivion is not installed, and no fixture in this repository contains a
real PHDA. So there is nothing here to validate an encoding against, and writing
guessed bytes into a user's scene data is worse than offering no editor.

The `RawSubrecordWidget` factory for SCEN now carries a visible notice saying the
phases are shown as stored bytes and cannot be edited yet, rather than leaving a
user to wonder. `test_scenrecord`'s PHDA fixture was also corrected: it used to
annotate arbitrary bytes as "phase count" and "per-phase flags", an invention
that could easily have been mistaken for a specification. It now states plainly
that the bytes are arbitrary and that the test proves only byte preservation, not
structure.

To unblock this, one of the following would do it: a real PHDA sample from a mod
that uses scene phases; an Oblivion install (MORGS, and Oblivion's own scripts);
or a documented layout cross-checked against several real scenes. With any of
those, the work is the same shape as the NIF container: decode, edit, re-encode,
and prove byte-exact round-trip for untouched phases.

**The container, keyword and spell tables now commit their vectors.** All three
rendered their vector and mutated it only on Add and Remove: typing a new Form ID
into a cell changed nothing at all, and Add inserted a null FormID with count 1
â€” which every reference check skips, because 0 means "unset". They are now two
small table classes (`FormIdVectorTable` and `ContainerItemsTable`) that write
cell edits straight back, validate the cell through `parseFormId`, normalise
what is displayed, and mark a rejected cell with a tooltip and a red background
instead of popping a modal dialog per keystroke. Add selects the new row and
opens it for editing rather than leaving a silent null reference.

Writing the container version surfaced a second, worse bug: it captured its
refresh flag and its refresh lambda **by reference from constructor locals**, so
every later cell edit read freed stack memory â€” the flag was observed holding
values like 56 and 144, and no edit ever reached the record. That is why both are
now QObject-derived classes whose state outlives the constructor. The same class
of bug was latent in the old Add/Remove handlers, which also captured by
reference; it simply had never been exercised because nothing connected
`itemChanged`. A related fix was needed too: the count handler originally called
`refreshTable()`, which deletes every item including the one whose signal was
still being delivered, so Qt touched freed memory as the emission unwound; the
cell is now normalised in place.

`test_formidvectortables` drives all of this the way a user does â€” set a cell,
click Add, click Remove â€” and checks the component vector actually changes, that
an unparseable Form ID and a bad count are both rejected with the previous value
intact, that untouched rows are unaffected, and that the container's count column
commits at all. It reports through `fprintf` rather than `qWarning` because
linking the view library installs the application's log handler, which swallows
Qt messages.

### Series 6 â€” Archive orchestration, older BSA targets, and extraction safety

**Priority: P1 file workflow.** The current v0x69 writer now has correct folder
records, LZ4 frame compression, stored fallbacks, independent table tests, and
product UI wiring. Remaining gaps are explicit source-root/archive-path
mapping, v0x67/v0.68 BSA targets for Oblivion/Fallout/Skyrim, explicit BA2
GNRL/DX10 selection, and containment-safe bulk extraction. The current UI
passes absolute paths to the writer, which reconstructs the root from the
output directory; `ArchiveBrowserDialog::extractAll()` does not canonicalize
entry names before joining them to the destination.

Introduce explicit `sourcePath`/`archivePath` entries or a source root,
versioned archive targets, and canonical extraction checks that reject absolute,
drive-qualified, UNC, and `..` paths. Use `QSaveFile` for output replacement.
Synthetic malicious-path, Unicode-name, duplicate-name, differing-root, and
v0x67/68/69 fixtures are required. **Status 2026-09-26 â€” game target presets
done.** BSA creation now accepts an explicit source root, supports v0x67/v0x68
zlib targets alongside v0x69 LZ4, and writes extracted files through `QSaveFile`.
Archive browser bulk extraction rejects absolute, drive-qualified, UNC, and `..`
entry paths before joining to the destination.

The remaining item, game-specific target presets, is now in place as
`BsaArchive::targetsForGame()` / `defaultVersionForGame()` / `createForGame()`.
Previously the Create Archive dialog hard-coded a single "BSA (Skyrim SE
archive)" entry and always wrote 0x69, which is silently the wrong format for a
Skyrim LE user. The dialog now offers only the formats the active document's game
uses, and for BSA it offers that game's accepted versions with a readable label.
Oblivion is 0x67 zlib, Fallout 4 is 0x68 zlib, and Skyrim offers 0x69 LZ4 (the
default) *and* 0x68 zlib, because the `Game` enum cannot distinguish Skyrim LE
from SE and the choice has to stay visible rather than being guessed. Morrowind
(MWSA) and Starfield (BA2) correctly return no BSA target, and `createForGame()`
refuses them rather than writing a wrong-format archive.

`test_bsatargets` pins the mapping, checks that exactly one target per game claims
to be the default and that every target is labelled, and â€” the part that matters â€”
writes and reads back a real archive at 0x67, 0x68 and 0x69, confirming each
carries the version asked for with the payload intact.

**Status 2026-10-04 â€” scoped.** "Broader archive UX" was a one-line placeholder
with no definition of done, so it sat at the bottom of the queue behind every
measurable defect. It is now an enumerated list, read off `src/view/window/
archivebrowserdialog.cpp` rather than imagined. Ordered by how much they actually
block someone using the dialog:

1. ~~**A flat, unsorted, single-selection list cannot hold a real archive.**~~
   **Done 2026-10-04.** The entry list is now a `QTreeWidget`: entries are grouped
   into real folder rows, the columns are sortable, and selection is
   `ExtendedSelection`. All three had to land together, because multi-selection is
   what makes item 5 possible and grouping is what makes the rows addressable.

   Two things this got wrong on the way, both worth remembering:

   - `new QTreeWidgetItem(nullptr)` does **not** add the item to the tree. Unlike
     `QListWidget::addItem()`, `QTreeWidget` leaves it detached and invisible, so
     the first build silently produced an empty view over a fully-loaded archive.
     The archive reported 75,408 entries and the widget had zero rows, which reads
     like a filter bug and was not one.
   - BSA stores entry names with `\`, BA2 with `/`, so the split has to accept
     both or every BSA folder collapses into one row.

   `testEntryTreeGroupsAndSorts` checks the tree against the archive's own entry
   list rather than against itself: grouping may not add, drop, rename or
   duplicate a path. That is the assertion that would have caught both bugs.
2. ~~**"Extract All..." extracts only the *visible* entries, but does not say
   so.**~~ **Done 2026-10-04.** `extractAll()` always acted on the filtered set,
   so the label misdescribed it. The button now reads "Extract All N..." when
   nothing is filtered and "Extract N Visible..." when it is, it disables itself
   when nothing matches, and the confirmation names the scope and the count before
   asking for a destination. `testExtractButtonReflectsFilterScope` pins all three
   states.
3. ~~**No progress, no cancel, and it blocks the UI thread.**~~ **Done
   2026-10-05.** Batch extraction is now `runBatchExtraction()`, shared by
   "Extract All Visible" and multi-select extraction, so the two paths cannot
   drift apart again. It shows a `QProgressDialog` with a working Cancel, and
   pumps the event queue once per file so the dialog stays live.

   Two decisions worth recording, because the obvious versions of both are wrong:

   - `processEvents(ExcludeUserInputEvents)` would have made the dialog repaint
     but also left the Cancel button dead, since it needs user input delivered.
     It processes all events instead, and the widgets that could change the
     extraction set — tree, filter, search, and the three action buttons — are
     disabled for the duration and restored afterwards.
   - `indices` is taken **by value**. It usually aliases `mVisible`, which a
     re-entrant `rebuildList()` could clear out from under a loop still reading
     its `size()`.

   The loop stays on the UI thread rather than moving to a worker: the archive's
   file handle would have to be marshalled across threads, for a job that is
   already a sequence of small, independent, per-file writes. The cost is that
   the dialog is modal during a batch.

   **Not unit-tested, deliberately.** The batch path ends in modal dialogs, so
   driving it headlessly would need the message boxes factored out behind an
   injection seam; `wasCanceled()` stopping the loop mid-way is therefore only
   manually verified. The containment check it depends on *is* covered
   (`testSafeExtractionPaths`).
4. ~~**No file metadata.**~~ **Done 2026-10-05.** The tree carries **Size** and
   **Compressed** columns, and the free-text preview blob is now a two-column
   metadata table (Name, Folder, Size, Compressed, Compression, Offset, Path, and
   a compression ratio when both sizes are known). Sorting on Size uses a hidden
   numeric key so "900 KB" does not sort before "1 KB".

   Two honesty fixes here:

   - Size now comes from `BsaFileEntry::rawSize()`, not `size`. The top bits of
     the on-disk size field carry flags, so reading `size` directly over-reported
     every flagged entry — a bug introduced with the tree two commits ago.
   - A recorded zero and an unrecorded field are not the same thing. The classic
     `'BSA\0'` family records no packed size at all, so the column reads "not
     recorded" instead of a confident "0 B", via `BsaArchive::recordsPackedSize()`.
     Displaying that unknown as a size would be a claim about the entry when it
     is really a fact about the format.

   Offset and Ratio are in the metadata table rather than as columns: they are
   diagnostic, not something you scan a list by.
5. ~~**No multi-select extraction.**~~ **Done 2026-10-04.** A multi-selection is
   extracted into a chosen directory, preserving the archive's folder layout
   under it, through the same containment check and `mkpath` that `extractAll()`
   already used — an archive entry name is not trusted to be a safe relative
   path. One selection still asks for a single file. Failures are summarised in
   one dialog rather than one modal per file, which would make a hundred-file
   extraction unusable.
6. ~~**Read-only.**~~ **Withdrawn.** No evidence the CK's browser can add or
   replace entries in an existing archive; archive creation is a separate dialog we
   already have.
7. ~~**No verify action / header display.**~~ **Withdrawn.** Likewise unsupported
   by the observed behaviour.
8. ~~**`scanDataDirectory()` is not recursive.**~~ **Done 2026-10-04.** Archives are
   now collected by an explicit descent (`findArchives()`), so a nested `Data` tree
   is no longer silently missing from quick-open. It matches by suffix rather than
   by QDir name patterns, because a name is matched against *every* pattern unless
   disjunction is requested — `"*.bsa"` and `"*.ba2"` together match neither, which
   is exactly what the first attempt did. `testArchiveDiscoveryIsRecursive` covers
   the nested case with a self-contained fixture, since Fallout 4 and Skyrim both
   keep DLC in the Data root and so cannot demonstrate the bug.

Deliberately unchanged: extraction containment checks (`..`, absolute,
drive-qualified, UNC), the `QSaveFile` write, and the per-game BSA target presets
are all done and stay as they are.

**Status 2026-10-04 â€” researched against the local Creation Kit, and the list
changed.** Evidence is from the installed `CreationKit.exe` (a Qt5 application,
so its labels are in the binary) and its `CreationKit.ini`. No source tree is
reachable on this machine â€” the `Genesis\...` paths this file quotes come from a
different host. Per the legal note at the top, none of the CK's wording is
reproduced here; this is observed behaviour, and the code keeps its own strings.

Two things the CK's archive browser has that we do not, in order of size:

1. **External-data collection.** **Done 2026-10-05.**
   The resolution problem was always the easy half, and it is solved: a plugin can
   reference a mesh that resolves fine because the *game* ships it inside a
   resource archive, and that file is simply absent from the mod. Validation
   reports nothing wrong, because the file genuinely exists — just not anywhere
   the mod can reach. So the distinction this feature needs is loose versus
   archived, not present versus absent.

   `ExternalDataCollector` (`src/model/tools/externaldatacollector.{hpp,cpp}`)
   does this in two steps. `buildPlan()` sorts every referenced asset into
   `toCollect` / `alreadyLoose` / `coveredByArchives` / `inNonResourceArchive` /
   `unavailable` without touching the disk, so the result can be shown before
   anything is written. `collect()` writes the collectable ones out preserving
   each asset's relative layout, through the same containment check the archive
   browser uses — an archive entry name is not trusted to be a safe relative
   path. Archives are opened once per run and their path indexes built from those
   same objects, so a plan drawing on one archive does not re-read its name table
   per file.

   `coveredByArchives` is deliberately not folded into `alreadyLoose`: nothing is
   on disk for those, they are merely covered by an archive the caller is
   shipping. Keeping the buckets apart stops "skipped" from being reported as
   "already there".

   The scan feeding it had a real bug, found by writing the tests:
   `AssetResolver::scan()` globbed archives non-recursively while walking loose
   files recursively, so an archive under `Data\DLC` was invisible to asset
   resolution yet visible to the browser listing the same directory. Both are
   recursive now — and the first attempt at that fix filtered on `QDir::Dirs`,
   which visits only directories and so missed every archive in the Data root.
   `resolverFindsArchivesAtTopLevelAndNested` pins both directions.

   **Done 2026-10-05 — the UI exists.** `CollectExternalDataDialog`
   (`src/view/window/collectexternaldatadialog.{hpp,cpp}`) lists the plan
   (asset, state, source archive, referencing records), offers the two options, and
   collects on a worker thread with a real Cancel button and a progress bar that
   names the file being written. The plan is rebuilt at collect time rather than
   reused, because the user may have changed a filter or added files since it was
   built and writing a stale plan would quietly do the wrong thing.

   It is a **modeless top-level window**, not a modal panel, and that is
   deliberate: on a two-monitor setup the useful arrangement is the browser on one
   screen and the plan on the other, and a modal dialog would block the browser
   you are reading from. It is also usable with the browser closed. Both windows
   persist their geometry, and the collection window clamps its initial size to
   the screen it opens on, so a size chosen for a large display is not imposed on
   a laptop.

   Launched from the browser's "Collect External Data..." button, which is enabled
   only when a plugin is open — collection works from a plugin's references, so
   there is nothing to collect without one.

   **Done 2026-10-05 - the auto-run setting and the codec id.** The
   auto-collect-on-open behaviour is a real preference (`[Archive] AutoCollectOnOpen`
   in the editor config, `Preferences > Archive`). `MainWindow` reads it when it
   opens the browser and calls the browser's public `launchCollectionDialog()`,
   which is a no-op when no plugin is open - so opening the browser without a
   document still does not pop a collection window with nothing in it. The
   collector reads the codec id from the tool INI now, not a literal.

   `AudioPipelineTools::wwiseExternalCodecId()` takes the tool INI path and
   defers to `ResourceArchiveConfig::defaultExternalCodecId()`, falling back to
   the Creation Kit's `4` only when the INI does not name one. This is what
   removing the hardcoded constant actually required: there were no production
   callers, so the function's *signature* was the only thing forcing the value
   to be baked in. The fallback is still a literal, but it is now the documented
   last resort rather than the answer to every question.

2. **INI-driven archive configuration.** **Reader done 2026-10-05.**
   `IniFile` (`libs/files/ini/inifile.{hpp,cpp}`) is a tolerant sectioned INI
   reader — the tree had none. The only hand-rolled scanner is scoped to `[MMS]`,
   has no production caller, and cannot represent a repeated key, which this
   configuration needs. It is deliberately not `QSettings`, which reinterprets
   keys and arrays on the way out; these files are read for interoperability.

   `ResourceArchiveConfig` reads the archive lists and the default external codec
   id. Two corrections to the note this replaces:

   - There are **two** archive lists, not one: `SResourceArchiveList` (34 entries
     on the Starfield install here) *and* `sResourceIndexFileList` (15 texture and
     LOD archives). They do not overlap, and merging them would claim 15 archives
     are resource archives that are not, so they stay separate and
     `allNamedArchives()` unions them only for a membership test.
- The codec id is now *read*, not hardcoded. `AudioPipelineTools::
      wwiseExternalCodecId()` takes the tool INI path and defers to this config,
      falling back to `4` only when the INI does not state one.

   Lookups are case-insensitive because the file is not self-consistent: one
   section carries both `sResourceIndexFileList` and `SResourceArchiveList`.

**Done 2026-10-05 - there is now somewhere to point at it.** `Preferences >
   Archive` has a "Tool INI" field and an "Auto-collect" checkbox. The INI path
   is stored as `[Archive] ToolIniPath`, passed by `MainWindow` into the browser's
   `setToolIniPath()`, and it overrides the previous "look for CreationKit.ini
   beside the data directory" guess. When the field is blank the derived guess
   still runs, so the behaviour for anyone who sets nothing is unchanged. The
   `[Archive] Archives` array that `loadSettings()` read and `saveSettings()`
   never wrote is now written back on save, so the read side is no longer dead.

**Two items from the list above are withdrawn as unsupported speculation.**
Nothing in the binary indicates the archive browser can add or replace an entry
in an existing archive, or offers a verify action or container-header display.
Item 6 was therefore a guess dressed as a parity gap, and item 8 was the same.
Archive *creation* is a separate dialog we already have. Both are struck from
the list rather than left to be "found later" as phantom work.

Item 2 is reinforced rather than overturned: the CK's model makes scope explicit
(whole archives are the unit, with an explicit include/exclude toggle), whereas
our button says "Extract All" and quietly acts on the filtered set.

**What the research could not settle.** The binary does not expose the dialog's
per-widget labels, so the usability items above — the flat list, the missing
progress and cancel, the partial metadata — are *not* verified against the CK.
They stand on their own reasoning: 34,995 entries in a flat unsorted list is
unnavigable whatever the real CK does, and a synchronous 35,000-file extraction
with no cancel reads as a hang. Treat them as usability defects to fix on their
merits, not as measured parity gaps. Items 1, 2, 5 and 8 are now done on exactly
that reasoning.

**The Archive Browser list is closed.** Items 1-5 and 8 done, 6 and 7 withdrawn,
none verified against the CK beyond the reasoning recorded above. The INI path
setting and the auto-run-on-open preference that remained after the collection
UI landed are both done (2026-10-05), which closes the remaining gap from item 2.

**The archive browser is now a modeless window, and it holds a plugin handle.**
Two notes, because both are easy to get wrong later:

- It holds the plugin as a `std::function<Data*()>`, not a `Data*`. It outlives the
  document — that is the whole point of a window — so a pointer captured at
  construction would dangle the moment the user closed the plugin behind it.
  `MainWindow::setData()` re-installs the provider so the button disables itself
  rather than remaining live and doing nothing.
- `AssetReference` must be spelled `struct`, not `class`, in every forward
  declaration. MSVC encodes struct-vs-class into the mangled name, so
  `QVector<class AssetReference>` produces `?$QList@UAssetReference@` against a
  definition emitting `?$QList@VAssetReference@`, and the two do not link. This
  cost real time and would look like a missing source file rather than a
  spelling difference.


### Series 7 â€” Save-time and interactive validation

**Priority: P1 safety net.** The current validation command covers only
NPC, weapon, quest, and coverage validators. A separate plugin validator uses
an obsolete raw header layout and does not match the current 24-byte record
writer. There is no cross-record unresolved-FormID index, missing-master
check, parent/worldspace/cell validation, required-component check, or
navigable diagnostic model.

Build a Data-level reference index and per-record rule table covering unresolved
FormIDs, missing masters, invalid relationships, duplicate IDs, missing scripts,
quest/dialogue links, required components, and escaping asset paths. Add an
optional pre-save severity policy and remove the obsolete raw-byte validator
from the active path. Synthetic plugin graphs must prove every diagnostic and
its source location. **Status 2026-09-26 â€” relationships, asset paths and the
save policy are in.**

`AssetValidator::validateReferences()` checks per-field references one record
type at a time and cannot see structural problems, so two rule families were
added and wired into `validateAll()`:

- `validateRelationships()` â€” a placed reference whose parent cell came from the
  load-time index and does not exist (or is missing entirely, as a warning), a
  placed reference whose base object does not exist, a cell whose owner does not
  exist, quest stage/objective/alias/script links, dialogue topic responses,
  response target topics, and a worldspace claiming a cell that does not exist.
  The last of these is the kind of error that otherwise only shows up as a
  worldspace that will not render.
- `validateAssetPaths()` â€” asset paths that are absolute, drive-qualified, or
  contain a `..` hop, checked textually without touching the filesystem since
  the asset may legitimately live inside an archive. Covers STAT, NPC_, WEAP,
  SOUN, WTHR and LIGH. An actor's model and icon live in components rather than
  the record struct, so those are read through the component set.

`shouldBlockSave()` is the pre-save policy hook: it answers whether a report
contains an error, with an overload taking an allowed-error count so a caller
can block, warn, or ignore. It is now wired into `MainWindow::saveActiveDocument()`
behind a **Tools > Validate Before Saving** toggle, so it is reachable and
remembered rather than an unused function. It is **off by default**: the real CK
does not block a save on validation, and a hard block on rules this project has
not finished verifying would be worse than the problem it prevents. When on, the
user is asked rather than silently refused.

Diagnostics now name the record in the message text as well as in `recordId`,
because the navigable report shows the message first.

**`validateAll()` needed a data-directory guard, now added.** It walks the data
directory, so passing it an empty or non-existent path sent `AssetResolver`
scanning from an invalid root: a test doing that ran for five minutes and then
overran the stack. It now stops after the data-side rules and reports a warning
that asset existence and content checks were skipped. Two tests assert the call
returns in under five seconds for both an empty and a missing directory.

`test_assetvalidatorrelationships` builds small synthetic plugin graphs and pins
each rule: clean and empty paths accepted, backslash and forward-slash parent
hops, absolute and drive-qualified paths, actor paths sourced from components, a
REFR with no parent cell (warning) versus a missing one (error) versus a clean
one, a cell with a missing owner, four kinds of dangling quest/dialogue link, a
fully wired graph that must produce nothing, and both save-policy overloads.

**Status 2026-10-05 — Series 7 is complete.**

- **Obsolete validator removed:** `PluginValidator` (`libs/files/esm/pluginvalidator.{hpp,cpp}`)
  read fixed 256-byte master buffers and an obsolete header layout; it had zero production
  callers and was removed from the tree and `CMakeLists.txt`.
- **Master index range validation:** `AssetValidator::validateMasters()` now checks the high byte
  of every FormID across all collections against the declared master count. Indices pointing
  past declared masters (excluding 0xFE light-master and 0xFF runtime IDs) are reported as Errors.
- **Cross-collection and component reference index:** `AssetValidator::validateReferences()` was
  extended across all collections (including Armor, Container, Book, Activator, Enchantment,
  Faction, Package, Location) and dynamically traverses `FormComponents` properties via
  `FormEditorProperty` and `FormArrayEditorProperty` to validate all component-based references.
- **Duplicate EditorID check:** `AssetValidator::validateEditorIds()` checks case-insensitive
  EditorID uniqueness across all collections and reports duplicate EditorIDs sharing differing FormIDs.
- **Required component validation:** `AssetValidator::validateRequiredComponents()` verifies
  mandatory engine data: placed references must have valid base objects (`baseId != 0`), actors
  must specify a race, statics must provide a 3D model path, and quests must carry an EditorID.
- **Script reference check:** `AssetValidator::validateScripts()` checks script FormIDs on
  quests and dialogue responses against known script and record IDs.
- **Navigable diagnostic model:** `ObjectWindowModel::findRecord()` locates records by either
  EditorID or FormID (hex and formatted). `ObjectWindowDialog::selectRecord()` expands the
  hierarchy, selects, centers, and raises the window. `MainWindow` wires
  `ValidationReportDialog::navigateToRecord` to `selectRecord()`.
- **Unified validation:** `MainWindow::runValidation()` runs `AssetValidator::validateAll()`
  alongside the legacy record validators and surfaces all diagnostics in the Warnings dock.
- **Tests:** `test_assetvalidatorrelationships` expanded with 7 new test slots covering
  duplicate EditorIDs, unique EditorIDs, required components, valid components, script
  validation, master index range enforcement, and `findRecord` navigation; all 27 tests pass cleanly.

### Series 8 â€” Replace pseudo-save editors with active-document transactions

**Priority: P1 correctness.** Weather/light and water editors discover GMST
records by EditorID substring and write standalone flat streams instead of
saving the active document. AI Package and Dialogue Tree save paths call
record operations without first saving their writer streams. These controls
look like CK editors but can omit records, bypass the current document, and
cannot be trusted as active-plugin transactions.

Route these dialogs through `Data`, `AddRecordCommand`,
`EditRecordCommand`, and the document save path. Replace heuristic setting
discovery with game/version-aware catalogs and implement actual WTHR/LIGH/
SOUN/WATR editing where advertised. Synthetic record tests must prove active
document save, reload, and undo for each workflow. **Status 2026-09-25 â€” core
expanded.** Weather/light, water, and AI Package editors now save the active
Document instead of writing standalone ESM streams; AI Package creation uses
allocated FormIDs and `AddRecordCommand`. Dialogue save/add/remove paths use
typed `EditRecordCommand`/`AddRecordCommand` plus parent-index commands. Full
WTHR/LIGH/SOUN/WATR editing and synthetic active-document round trips remain.

**Status 2026-10-06 — Series 8 is complete.**

- **DialogueTreeEditor active-document transactions:** Refactored `DialogueTreeEditor` to save
  through `MainWindow::saveActiveDocument()` via callback instead of exporting standalone flat
  ESM streams. Creating DIAL records allocates FormIDs with `Data::createNewRecord(Type_Dial_)`
  and pushes `AddRecordCommand`. Creating INFO records allocates FormIDs, appends to parent
  DIAL `responseIds`, and commits atomically as a `MacroCommand` containing `AddRecordCommand`,
  `EditRecordCommand<DialRecord>`, and `SetInfoParentDialCommand`. Deletion unlinks the response
  from parent DIAL `responseIds` with `EditRecordCommand` and `SetInfoParentDialCommand`, then
  removes the record with `removeRecordWithUndo`.
- **Weather & Light editor catalogs & WTHR/LIGH editing:** Replaced substring matching in
  `WeatherLightEditor` with `WeatherLightCatalog`, classifying canonical settings per game
  generation (Morrowind, Skyrim/Oblivion/FO4/Starfield) with categories and descriptions.
  Added direct editing of WTHR (`WthrRecord`) and LIGH (`LighRecord`) records alongside
  the GMST settings, routed through `AddRecordCommand`, `EditRecordCommand<WthrRecord>`,
  `EditRecordCommand<LighRecord>`, `EditRecordCommand<GameSetting>`, and `removeRecordWithUndo`.
- **Water editor catalogs & WATR editing:** Replaced substring matching in `WaterEditor`
  with `WaterCatalog`, categorizing canonical water GMSTs and GLOBs. Added direct editing
  of WATR (`WateRecord`) records alongside game settings and global variables, routed
  through `AddRecordCommand`, `EditRecordCommand<WateRecord>`, `EditRecordCommand<GlobalVariable>`,
  `EditRecordCommand<GameSetting>`, and `removeRecordWithUndo`. Re-enabled the Add Item button
  and hooked Save Changes directly to `MainWindow::saveActiveDocument()`.
- **AIPackageEditor delete undo:** Fixed `onDeletePackage()` to use
  `removeRecordWithUndo()` on `mData->getPackCollection()` with `mData->getUndoStack()`.
- **Object Window transactional wiring:** Extended `ObjectWindowDialog::onDoubleClick` to
  open transactional edit forms for `CkId::Type_Ligh_` and `CkId::Type_Wate_`.
- **Engine serialization fixes:**
  - Fixed `Collection::insertRecord()`: index keys were previously inserted case-sensitively
    while `searchId()` searched case-insensitively, preventing newly added records from
    being found.
  - Fixed `WateRecord::load()` and `save()`: added missing `FULL` subrecord serialization
    and synchronized with `TESFullName_Component`.
  - Fixed `DialRecord::save()`: emit `INAM` subrecord when `responseIds` is non-empty.
- **Synthetic tests:** Added `testDialogueActiveDocWorkflow`,
  `testWeatherLightActiveDocWorkflow`, `testWaterActiveDocWorkflow`, and
  `testAIPackageActiveDocWorkflow` to `test_editor_writeback.cpp`. Each workflow verifies
  FormID allocation, command push, undo revert, redo restore, active document save to disk,
  and reload verification into `Data`. All 17 tests in `test_editor_writeback` pass cleanly.

### Series 9 â€” NIF animation write-back

**Priority: P1 asset authoring.** `AnimationEditor` loads an in-memory NIF
animation model but discards the source parser/path and exposes only JSON/XML
import/export. `NifAnimationWriter` exists but is not connected to the editor,
rejects keyframe-count changes, and replaces the original non-atomically.
Existing animation tests do not cover NIF persistence.

Retain the parser and source path, convert edits back to controller/data blocks,
support add/remove/replace operations, preserve unknown blocks, and use
`QSaveFile` for replacement. A synthetic NIF must load, edit, save, reload, and
prove both changed keyframes and preservation of unrelated blocks. **Status
2026-09-25 â€” internal dialect done, real Bethesda blocks done, Skyrim 1.5
keyframe encoding done.** `AnimationEditor` keeps the parsed source NIF
and its path, and a `Save NIF` action writes edited channels back (Euler edits
are converted to quaternions). `NifBlockFile` reads and writes the real
"Gamebryo File Format, Version 20.2.0.7" container while keeping the header,
string table and every block payload verbatim, so a save only rewrites the
blocks it deliberately patches and unknown blocks cannot drift. The layout is
verified against shipped files: `test_nifblockfile` re-serializes a sample of
Skyrim's NIFs byte for byte (checked against all 22,044 NIFs in
`Skyrim - Meshes0/1.bsa` while the format was derived). Two container bugs
were found and fixed in the process: the header's post-author `u32` only
exists in the Starfield-era header, and the per-block footer is a separate
trailing table rather than a per-block suffix. `NifAnimationWriter` now resolves
a controller's keyframe data through the node's own controller reference (the
controller field layout changed between game generations) and follows the
1.5 `controller -> interpolator -> data` and 1.6+ `controller -> data` chains.
The writer refuses to touch any keyframe block it cannot reproduce byte for
byte, so an unconfirmed layout is declined instead of corrupting the file.

**Status 2026-10-04 â€” keyed/idle event round-trips done at the model level.**
The clip marker list is no longer an editor-only decoration: a load merges the
`NiTextKeyExtraData` keys from each controller sequence's `text_keys` ref, and
a save writes `AnimMarker`s back through
`NifAnimationWriter::setClipMarkersToNif()` to the matching NiControllerSequence.
There is no UI tree for authoring a schedule beyond adding/removing markers;
when the marker set must survive, the save path serializes it as NIF text keys.

**Status 2026-10-04 â€” channel-preserving editor payload done.** The flat
`TransformKeyframe` write path is no longer the only edit representation. The
loader attaches `NiTransformDataRaw` to each animation channel, the timeline
undo commands update that raw payload through `NifAnimationWriter`, and Save
NIF encodes the raw payload for channels that have one. The flat keyframe
list remains the display model, but a channel added/removed/moved from it is
upsert/remove/insert against the raw per-channel groups. Edited grouped
channels still become linear when the GUI moved keys; unchanged channels keep
their original interpolation and tangents through the bit-exact payload.


**Status 2026-10-06 — Series 9 is complete.**

- **Parser and source path retention in AnimationEditor:** `AnimationEditor` now retains the
  source path (`mSourceNifPath`) alongside the parsed source representation:
  `std::unique_ptr<NifBlockFile> mSourceBlockFile` for Bethesda/NetImmerse containers and
  `std::unique_ptr<Nif::NifParser> mSourceParser` for internal dialect NIFs. Public programmatic
  APIs `loadNif(path)`, `saveNif()`, `sourceNifPath()`, `animation()`, `undoStack()`,
  `sourceBlockFile()`, and `sourceParser()` are exposed. Loading seamlessly falls back to
  `NifParser` when opening internal dialect files.
- **Atomic persistence via `QSaveFile`:** Refactored `NifParser::save()` to serialize into
  an in-memory byte array and commit atomically using `QSaveFile`, matching `NifBlockFile::save()`.
  Partial or corrupted files from interrupted writes are eliminated.
- **Unified single-pass animation writer:** Implemented `NifAnimationWriter::writeAnimationToNif()`,
  replacing the repeated per-channel file reloading and re-saving loop with an in-memory batch
  update of all clips, channels, keyframes, and markers, committing the modified container to disk
  in a single atomic pass with `QSaveFile`.
- **Keyframe count operations & channel preservation:** Supported keyframe add, remove, and
  replace operations across channels. Flat resampling preserves per-channel time bases on
  real multi-channel meshes so unchanged channels retain exact timings without drift.
- **Synthetic NIF persistence test:** Added `testSyntheticNifEditorPersistence()` in
  `test_nifanimation.cpp`. The test builds a synthetic NIF with an animated bone and unrelated
  geometry (shapes, materials, texture paths, child nodes), loads it into `AnimationEditor`,
  performs modify, add, and remove keyframe edits, saves atomically via `saveNif()`, and
  reloads independently via `NifParser` and a fresh `AnimationEditor` instance. The test
  verifies that keyframe counts and values are updated while 100% of unrelated geometry blocks,
  vertex data, UVs, and prop nodes are preserved. All 18 test slots in `test_nifanimation` pass cleanly.
**Open evidence gaps (measured, not assumed).** Three things are known to be
unverified and are worth recording precisely rather than as a single "needs
testing" line:

- `NiKeyframeData` (1.6+) is confirmed only against its own encoder, not
  against a shipped animated NIF. It does not appear in any Starfield NIF, and
  Starfield ships no HKX, so there is currently no sample of it on this
  machine; see the Starfield notes below.
- 218 of the 260 loose Starfield NIFs are rejected. They are third-party
  "Blender Mesh Plugin" exports, not Bethesda or Creation Kit output: the
  header parses correctly through the group table, but the exporter emits a
  section this build does not model, leaving the payload start 125 bytes
  early. Rejecting them with a precise error is intentional; supporting a
  non-conformant exporter is a separate decision.
- The 1.5 `NiTransformData` block grammar is implemented and measured in
  `walkNiKeyframeData`; there is ample same-generation data (Skyrim SE 1.5
  supplied 4,533 blocks, Oblivion thousands more). A channel-preserving
  semantic representation now exists at the writer/editor level.

**Status 2026-10-04 â€” Fallout 4 archives and meshes now read, and the
`NiKeyframeData` gap is now measured rather than assumed.** Two independent
blockers were in the way, both found by measuring real archives rather than by
reading a format description:

1. **`BTDX` has two header shapes and the version word does not tell them
   apart.** Starfield writes a 32-byte header (36 for v3); Fallout 4 writes 24.
   `readBtdx()` unconditionally consumed a trailing `u64`, which reads the first
   file declaration as header tail, so **every** Fallout 4 archive failed to
   open. Both shapes are now tried and the one that validates wins â€” validated by
   every declaration carrying `0xBAADF00D` *and* the name table yielding exactly
   `fileCount` names. Measured across all 34 Fallout 4 `GNRL` archives present
   (versions 1 and 8, all stored uncompressed). Nothing is recorded on the object
   until a shape has fully proved itself.
2. **The `bs_header` export strings are four, not three, at `bs_version` 130.**
   Their membership is `unknown_int` above 130, `process_script` below 131,
   `export_script` always, `max_filepath` from 103 â€” and the two conditional
   words are mutually exclusive, so the run is fully determined by `bs_version`.
   The old fixed three-string read was right for Skyrim and Oblivion *by
   accident*: at `bs_version` 100 and below the three present strings are
   author/process_script/export_script with no `max_filepath`, so omitting
   `process_script` and reading `max_filepath` instead consumes the same number
   of bytes and only the labels differ. Fallout 4 ships `bs_version` 130, where
   all four are present, and the fixed read landed six bytes early â€” rejecting
   all 34,995 meshes. `process_script` is now read and re-emitted.

With both fixed, Fallout 4 reads: 34,995 meshes parse, and the sampled archives
round-trip byte for byte with every block walked. Fallout 4's meshes turn out to
carry `NiTransformData` with the 1.5 `controller -> interpolator -> data` chain,
**not** `NiKeyframeData` â€” so they do not supply the missing sample either. That
closes the question rather than the gap: `NiKeyframeData` (1.6+) is still
confirmed only against its own encoder, and no installed archive carries one.

Two smaller things this turned up, both left alone deliberately:
`Fallout4 - Textures*.ba2` are `DX10` rather than `GNRL` and still do not open
(that layout is the separate texture-archive item above).

**The channel-preserving codec is now validated on Fallout 4 as well.** The
fitter used to hard-filter `headerVersion() == "20.0.0.4"` and check blocks with
`tryNiTransformData20()`, a version-blind framer for that one layout, so every
other generation was silently untested â€” Fallout 4's 20,397 `NiTransformData`
blocks included. It now runs the version-aware
`NifBlockFile::decodeNiTransformData()` / `encodeNiTransformData()` pair on
**every** block, passing the file's own version, and requires the re-encode to be
byte-identical. The independent 20.0.0.4 framer is kept and still runs on the
20.0.0.4 blocks, asserted against that subset rather than against all of them, so
the test keeps an independent check as well as a version-generic one.

Effect, both measured:

- The default corpus went from 87 blocks at one version to **104 across three**
  (10.1.0.106, 10.2.0.0, 20.0.0.4), all byte-exact.
- Fallout 4 (`OPENCK_TEST_NIF_ARCHIVE` pointed at `Fallout4 - Meshes.ba2`)
  reaches **9,392 blocks at 20.2.0.7 across 429 distinct block sizes, every one
  byte-exact**, in about three and a half minutes. The archive holds 20,397
  `NiTransformData` blocks; 9,392 is what is reachable through a
  `NiTransformController` chain, the rest being driven by some other controller
  type. The sample cap is a named constant that `OPENCK_TEST_NIF_BLOCK_SAMPLE`
  can raise, and 400 â€” the value this originally used â€” was far too small to
  trust, since it saw 25 of those 429 sizes. Nothing failed at the larger sweep,
  but the point of running it is that a layout assumption can hold for the first
  few hundred blocks and break on a shape that only appears later.

The skip message was also wrong in a way worth recording: it claimed the archive
was "pre-20.2.0.5 containers with no block size table", which described the
archive the test had silently fallen back to rather than the one requested. It
now names the actual condition â€” no `NiTransformController` block resolved to an
addressable data block.

Measured after the fix: the whole `Fallout4 - Meshes.ba2` archive opens and
**34,995 of 34,995 NIFs round-trip byte for byte, every one walked**, in about
six minutes. That run needs `QTEST_FUNCTION_TIMEOUT` set, because the test is
already registered with `openck_add_heavy_test()` â€” which supplies that variable
through the CTest environment but not to a directly-launched executable. An
earlier revision of this note called the bare-exe watchdog a limitation; it is
only an artefact of running the exe without the variable ctest sets.

**Starfield BA2 â€” done, and it changed the animation target.** `BsaArchive`
now reads the Starfield `BTDX` container. Layout (verified against the shipped
archives): a 32-byte header (magic, version, `GNRL` tag, file count u32, name
table offset u64, trailing u64; 36 bytes with an extra u32 on the v3 variant),
then `fileCount` fixed 36-byte declarations (file hash u32, 4-byte extension,
directory hash u32, flags, offset u64, packed u32, unpacked u32, the
`0xBAADF00D` marker), then the data, then a name table of `u16` length + path
per file. Version 2 is zlib and version 3 a raw LZ4 block; Starfield writes
paths with forward slashes. `test_bsaarchive` covers opening the archive and
extracting NIFs back.

**The BA2 version field is not a monotonic series.** The Starfield container
is "version 2" while Skyrim SE is `0x69` (105) and Skyrim LE is `0x68`, so
`version >= 2` is *not* a valid way to detect the new layout â€” it rejects
every Skyrim archive. `BTDX` is the only reliable discriminator. This was
mistaken during this work and broke `test_bsawrite`, `test_xwmadecoder`,
`test_assetresolver`, `test_archivebrowser` and `test_nifblockfile` until the
existing suite caught it.

**Starfield keeps no HKX, and animation is not in the NIF either.** With BTDX
reading in place, every one of the 76 readable Starfield archives was tallied
by file extension: 1,472,873 entries in total, comprising `.mesh` (685,586),
`.wem` audio (328,603), `.ffxanim` (279,323) and `.nif` (110,124). There is
not a single `.hkx`. An earlier note in this section named HKX as the Starfield
animation target; that was wrong â€” it was an assumption, not an observation,
and the archive census disproves it.

A block-type census of 4,000 shipped Starfield mesh and face NIFs backs this
up: the only blocks present are geometry and skinning ones (`BSGeometry`,
`BSSkin::Instance`/`BoneData`, `SkinAttach`, `BSFaceGenNiNode`,
`BSWeakReferenceNode`, `NiNode`, shader/extra data). No `NiKeyframeController`,
no `NiKeyframeData`. The NIF container round-trips these files byte for byte,
so this is not a parsing failure.

Where Starfield animation actually lives is therefore still open, and the
candidates are Starfield's own `.mesh` binary format (whose `BsMeshData`
fragment OpenCK already decodes for geometry) and `.ffxanim` FaceFX animation,
which `REMAINING.md` Â§8 already places outside the current scope. Both are
substantially larger than the NIF work. Until one of them is parsed, the NIF
keyframe write-back in `NifAnimationWriter` cannot serve Starfield.

**Starfield `DX10` texture archives: the container is now mapped, the payload
is not.** BTDX reading covers `GNRL` only, so the 30 texture archives
(`Starfield - Textures01..11`, `LODTextures01/02`, `GeneratedTextures`, and the
per-quest `*- Textures.ba2`) still fail to open. The `DX10` header turned out to
be the *same* 36 bytes as `GNRL` (magic, version, type, file count, name table
offset, a u64 of 1, and a u32 compression method); only the declaration area
differs. Measured against `Starfield - Textures11.ba2` (1,327 files, LZ4):

- The declaration area is a flat run of **sentinel-terminated records of exactly
  two sizes**, 48 and 24, every one ending in `0xBAADF00D`. Walking them yields
  exactly 1,327 records of 48 bytes â€” precisely the file count â€” plus 2,786
  records of 24 bytes, totalling 130,560 bytes with no slack. A 48-byte record
  starts a file; the 24-byte records after it belong to that file.
- The 48-byte file record: `hash u32`, extension `char[4]` (`"dds\0"`, so it is
  NUL-terminated unlike `GNRL`), `dirHash u32`, then `u8 0`, `u8 3`, and
  `u16 24` â€” that 24 being the size of the DDS header that is *not* stored. Then
  `+24` is the **absolute file offset** of the file's first chunk, `+28` is 0,
  `+38` is **bits per texel** (16 on `_normal.dds`, 8 on the rest â€” BC7-family
  and BC5-family), and `+36` is the **base mip size in bytes** (1,048,576 for a
  1024x1024 16bpp texture, 524,288 for 8bpp, i.e. the 1-byte-per-texel BCn
  rule). Cross-checked: each file's `+24` equals the previous file's last chunk
  `off + f8`, so the chunks tile the data region contiguously and in order.
- The 24-byte chunk record: `offset u64`, `0 u32`, `packed size u32`,
  `uncompressed size u32`, `u16 first mip`, `u16 last mip`, sentinel. `packed
  size` is confirmed because `off + f8` lands exactly on the next chunk's `off`.
  The chunks are a partition of the mip list, e.g. observed: chunk[0] covers
  mip 0; chunk[1] covers mip 1 (BC4 1xBCn tile), last chunk spans the tail
  mips in order of dilation.

**Status 2026-10-02:** the earlier "..every texture has two chunks, mip 1 and
mips 2..10" note was wrong on the chunk numbering. Reading the per-chunk
`startMip`/`endMip` pair on actual tables shows the first chunk covers mip 0
and the chunks together tile `mip 0..numMips-1` contiguously; the file record's
`width`/type/format fields decode the DDS header u32. Therefore the existing extraction path (`buildDdsHeader` + appending every
chunk's decompressed bytes in order) already produces a complete DDS: every
mip level in the entry's numMips is covered by exactly one chunk range,
starting with mip 0. Confirmed by
`test_bsaarchive::testOpenStarfieldDx10ArchiveExtractsValidDds`: opens
`Starfield - Textures01.ba2`, extracts the first entries, asserts the magic
is `DDS ` and that `size == 148 + Î£ chunk.unpackedSize`. The +20/format and
bpp-at-+38 semantics are therefore resolved by use, not by continued
conjecture; only `+32` remains uncharted, and it is not needed to build the
DDS.

**Starfield mesh archives open with many weak-reference stub NIFs** (a single
`BSWeakReferenceNode` pointing at real geometry), so anything sampling these
archives must skip stubs or it will conclude the wrong thing â€” as an earlier
sample of this work did.

**Oblivion NIF support: DONE for reading and lossless saving. 7,962 of 7,962
`Gamebryo` NIFs in `Oblivion - Meshes.bsa` round-trip byte-exactly.** Note that
round-tripping and being *block-addressable* are different claims: the first means
a file loads and saves back unchanged, which holds for all 7,962 whether the
block region was split or kept as one opaque run. The second means the blocks
were individually located and typed, which is all 7,962 â€” see the walk
frontier below.
`test_nifroundtriparchive` walks the whole archive (~110 s, on a local drive so it
is fully reproducible) and asserts that every `Gamebryo` file survives a load and
a save unchanged.

The cause was measured from real bytes, and the first guess was wrong. The header
line was the easy part: `NifBlockFile` matched one exact string,
`Gamebryo File Format, Version 20.2.0.7`, and now matches the shape
(`Gamebryo File Format, Version <maj>.<min>.<patch>.<build>`), recording the
dotted version via `headerVersion()`.

The real difference is that **three header fields were added part-way through the
`Gamebryo` line, and an older file has none of them.** Decoded from a 229-byte
`20.0.0.4` file whose single block is a `NiNode` named "Scene Root" that consumes
the file exactly, and confirmed against the vendored nifgen `Header` struct
(`build/blender/.../nifgen/formats/nif/nimain/structs/Header.py`), which gates
each field on a version:

| field | present from | absent in `20.0.0.4`? |
|---|---|---|
| `endian_type` (u8) | `0x14000003` (20.0.0.3) | **yes** â€” reading it anyway picks up the low byte of `user_version` |
| `num_strings` / `max_string_length` / `strings` | `0x14010001` (20.1.0.1) | **yes** |
| `block_size[num_blocks]` | `0x14020005` (20.2.0.5) | **yes** |

The missing size table is the significant one: without it the file records nothing
that delimits one block from the next, so the payload region cannot be split. Those
files therefore load and re-save byte for byte, but their block region is kept as
one opaque run and `hasIndividualBlocks()` returns false. Callers that want
individual blocks must check it.

Measured result over the archive (7,962 `Gamebryo` files, **0** failures):

| header version | count |
|---|---|
| `20.0.0.4` | 7,282 |
| `20.0.0.5` | 100 |
| `10.2.0.0` | 490 |
| `10.1.0.106` | 82 |
| `10.1.0.101` | 8 |

The `10.x` files are what the `unsupported byte order 10` failures were: 580 of
them, and the whole group is now explained by the missing `endian_type` byte.

**Status 2026-10-04 â€” the 70 `NetImmerse File Format` files now load and
re-save byte for byte.** They are the Morrowind-era container, not a
`Gamebryo` variant, so `NifBlockFile::parseNetImmerse()` reads them instead of
`parse()`, and `isBethesdaNif()` matches both header lines. All 70 are covered
(41 at `10.0.1.0`, 23 at `10.0.1.2`, 4 at `4.0.0.2`, 1 at `3.3.0.13`, 1 at
`4.2.1.0`), and `test_nifroundtriparchive` now *asserts* the round-trip instead
of counting them.

Three things about this container are worth recording, because each one is a way
to reject a file that is perfectly valid:

- **The export header is not derivable from the version.** A shipped `10.0.1.0`
  has no `bs_header`; a shipped `10.0.1.2` has one (`bs_version` 1 or 3). Both
  readings are tried and the one that lands on a recognisable first block wins,
  which is the same "try it, then prove it" rule `load()` already uses for
  Gamebryo's `unknown_int`.
- **Its strings are `ExportString` (a u8 length including the NUL), not
  `SizedString` (u32).** Reading a u8 length as a u32 picks up the first three
  characters of the text as the length; that one mistake is what made an earlier
  reader reject all 23 `10.0.1.2` files while accepting the 41 `10.0.1.0` ones.
- **Below `5.0.0.1` there is no type table at all** â€” each block carries its own
  sized type name inline, so the header ends right after `num_blocks`.

**Block addressability is now solved for 4.x.** `splitNetImmerseBlockRegion()`
walks the payloads of every 4.0.0.x block through the `netImmerseWalkers()` table
and only accepts a walk that lands exactly on the trailing root table, so
`hasIndividualBlocks()` is true for these files. The table was filled in by
surveying `Morrowind.bsa` and adding a layout per distinct type the walk refused
(the survey lives in `test_nifrealgeometry`, which samples the archive and fails
on any file that does not split). Two things the archive taught that the
declarations do not say: every presence flag in 4.x is a whole u32 rather than a
byte, and a key's width follows from its interpolation *and* its value size.

Files whose payload types are not in that table still leave the region opaque
(`count()` 0) and report the offending type in `lastWalkError()`. For those,
`NifAnimationWriter` says so in the log and declines rather than falling through
to a generic "no controller blocks" complaint that would read as a parse failure.

**Oblivion is installed and reachable, which changes what is knowable â€” and
immediately exposed a second gap.** `test_ntdlayout` prefers
`F:/XboxGames/.../Oblivion GOTY English/Data/Oblivion - Meshes.bsa` over the
on-demand Skyrim archives, because Oblivion sits on a normal local drive and is
always fully resident. The archive opens fine (it is **BSA version 0x67**, an
independent confirmation of the Oblivion target preset). It now parses those
headers cleanly â€” but still samples **zero** `NiTransformData` blocks, for the
reason above: Oblivion meshes are all pre-20.2.0.5 containers, so no individual
block is addressable to hand to the fitter. The test skips with that explanation
rather than reporting a meaningless "no layout fits" verdict, and the skip is now
honest about which of the two reasons applies.

So `NiTransformData` fitting is blocked on a different prerequisite than it was:
not the header line, but per-block payload parsers for the pre-20.2.0.5 container.
Recovering block boundaries there means parsing each block type's own field layout
in order, which is how the reference reader does it (nifgen's `read_blocks` simply
parses blocks back to back and only consults a size table when the version has
one). `test_nifroundtriparchive` now measures what that costs, because the
obvious plan turns out to be the wrong one.

**Current walk frontier (measured 2026-09-30, re-derive with `OPENCK_TEST_NIF_CENSUS`).**
**Splittable files: 7,962 of 7,962, up from 1. No file in the archive is opaque.**
The round-trip is byte exact across all 7,962, which is the constraint that
mattered: every layout below was confirmed against the reference reader's
`io_start`/`io_size` before being believed, and a wrong one degrades to the opaque
fallback rather than corrupting anything.

**All 321 files that carry `NiTransformData` are addressable**, so `test_ntdlayout`
now runs rather than skipping.

The count moved only when the *walk* was fixed, not when handlers were added.
Three bugs were each worth thousands of files, and in every case the census
attributed the failure to a block further along than the one that was wrong:

- `NiTriShape`/`NiTriStrips` are `NiTriBasedGeom` (a data ref, a skin ref and a
  `MaterialData`, nine bytes) and were being read as a `NiGeometry` bounding
  sphere plus a skin ref, twenty bytes. Eleven too many, so every later block
  landed eleven bytes early. The bounding sphere only exists for a 20.2.0.7
  particle-system case.
- A block's bytes start *before* the per-block zero tag, not after. Versions up
  to 10.1.0.106 put a four-byte zero in front of every non-`bhk` block, and the
  walker consumed and discarded it â€” four bytes lost per re-serialized block.
- The header re-emitted the group table from a parsed member, dropping four bytes
  on any file whose reference and group tables are empty, because the
  block-reference table is not modelled. Those bytes are now kept verbatim.

**Three declared field widths are wrong in nifgen, and each cost real coverage:**

| field | declared | on disk |
|---|---|---|
| `HavokFilter` | layer + flags + group (6 bytes) | one packed u32 (**4**) â€” worth 4,234 files |
| `TexDesc.uv_set` | ushort | u32 |
| `NiAlphaProperty.threshold` | float | a byte holding 127 |

`NiSkinInstance`'s bone array is declared `BoneData` at 70 bytes per bone and is
actually one ref per bone (28 bytes for three bones). Fixing it moved nothing,
because those files had already lost their position earlier.

**Attribution is unreliable by construction** and continues to mislead: the
6,161-file class blamed `bhkMoppBvTreeShape` and the block actually wrong was the
`bhkNiTriStripsShape` before it. Two earlier reports were bucketed per file
because the reason string embeds a byte offset, and a bucket keyed on something
that changes per failing file cannot be aggregated. `tools/nifwalkdump` prints the
offsets the walk got right before failing, which is what makes the first
divergence findable rather than guessable.

**Two ways this project loses a layout silently, both worth checking first on any
new block type.** A duplicate `add()` registration is overwritten by the second
call with no diagnostic â€” a `bhkBlendCollisionObject` was registered correctly and
then again to the plain collision-object walker, so the type looked handled and
was not. The same happened with a three-argument overload of `walkNiPSysModifier`
that nothing called and whose comment described the wrong layout. And
`read %3` in a walk error is *bytes consumed*, not bytes expected, so a failure
naming a block some way downstream is usually displaced damage: `bhkTransformShape`
read four bytes too few and the census blamed the `NiNode` after it.

Measured before the frontier is worth re-reading: the archive declares **113
distinct block types**. A file only becomes addressable if *every* block in it can
be walked, so coverage is a whole-file property, and the cumulative curve over the
most frequent types is:

| types implemented | files addressable | of which carry `NiTransformData` |
|---|---|---|
| top 5 | 100 / 7,962 | 0 |
| top 10 | 328 | 0 |
| top 15 | 2,895 | 0 |
| top 20 | 4,182 | 2 |
| top 30 | 6,100 | 5 |
| top 40 | 6,911 | 5 |
| all 113 | 7,962 | 321 |

Only **321 of 7,962 files carry `NiTransformData` at all**, and between them they
contain **102 distinct block types**. So the tempting milestone â€” "implement the
twenty commonest types, which covers half the archive" â€” would have been a large
body of work that unblocked **2** of the 321 files the `NiTransformData` fitter
actually needs. The animated meshes that carry it are precisely the files that
also pull in the particle, physics, skinning and morph families, so "common" and
"needed" are almost disjoint sets here.

Recorded so the next attempt does not spend itself on the top-20 plan. The real
choice is: implement ~102â€“113 payload walkers (a large but bounded project that
finally makes these files block-addressable and unblocks the fitter), or accept
that the pre-20.2.0.5 container is read-and-save-only for now.
`test_nifroundtriparchive` recomputes the curve and the frontier on every run â€”
write it to `OPENCK_TEST_NIF_CENSUS` to read the table, since the log level pins
`qInfo` to Error and discards it otherwise.

**The last eight files: generated, not malformed.** The 102â€“113 walker project is
finished and the frontier is closed, but the final eight were worth recording
because the diagnosis was the opposite of what it looked like. The eight
`meshes/landscape/lod/*.nif` meshes reported "walk ended leaving N bytes". The
walk was correct: it stopped exactly where the root table sits, reading one root,
block zero â€” where a conforming writer puts it, and where the reference reader
lands too. The bytes after it belong to no block.

The cause is provenance, not format. These are the distant-terrain LOD quads, and
they are *generated* rather than exported: tes4ll, which lists a NIF exporter
among its features, writes them, so a valid NIF is followed by the tool's own
payload. The block payloads decode exactly per the field list, which is why this
never looked like a walker problem â€” and why the reference reader also fails on
them, with "End of file not reached", for the same reason rather than a different
one. (Their residual data is not a uniform array either: values in the thousands
where one file has 88 vertices, no consistent element width across files, so it
is not a payload the format describes.)

The fix is to read the root table where the walk ends and keep whatever follows
as trailing bytes, the way the header tail and per-block footers already are.

**Loosening an exact-match check is how a real bug gets masked, so the safety
argument is the part worth keeping.** Nothing is scanned: the root count is read
at the position the walk ended, so a walk that is a few bytes out still has to
find a root count in range there. And a trailing remainder is accepted only when
at least one root was read â€” a zero read as a root count satisfies every other
test, so without that condition a mis-walk would quietly become a pass. The
archive test asserts byte-identical re-saves for all 7,962 either way, so this
cannot hide a wrong layout in the output.

**Block-walking framework is in place; one format discrepancy is blocking it.**
`NifBlockFile` now recovers block boundaries by walking each block's fields the
way the reference reader does, guarded so a wrong layout cannot do damage:

- Walkers are strict per block, and the walk is accepted **only** if it lands
  exactly on the trailing `num_roots` + root-ref table with nothing left over.
  Anything else falls back to the opaque region, so a misread type degrades to
  "read and save" instead of shifting every later block.
- `hasIndividualBlocks()` reports which happened, and `lastWalkError()` names the
  block type that stopped the walk, so the test can report the next type to
  write rather than swallowing it.
- 14 walkers are written (the `NiObject`/`NiObjectNET`/`NiAVObject`/`NiExtraData`
  /`NiGeometry` chains, `NiNode`, `NiTriStrips`, `NiTriStripsData`, `BSXFlags`,
  `NiStringExtraData`, `NiBinaryExtraData`, `NiKeyframeData` and the
  transform/float/bool/pos/color data and controller/interpolator chain).

**The discrepancy, resolved: a per-block tag word, not a surplus field.** An
earlier note in this file claimed a 4-byte surplus in `NiObjectNET` between a
node's name and its `flags`. That was wrong, and the mistake is worth recording
because it nearly sent the work down a false path. Chasing it produced the actual
answer: **up to and including `10.1.0.106` every non-`bhk` block is preceded by a
u32 that must be zero**, and the walker was not consuming it.

The evidence is a `10.1.0.106` file whose block region opens with a zero word
immediately before its first block's name:

```
306 = 0x00000000   <- per-block tag, not an empty name
310 = 15           <- name length
314 = "MS14LongGrass01"
329 = 1, 333 = 1, 337 = 0xFFFFFFFF, 341 = 0x0010   <- count, ref, controller, flags
```

Consuming the tag lines that file up completely; without it the name is read two
words early, which is what looked like a surplus field. With the tag handled, the
whole archive walks past `NiNode` â€” **block 0 no longer fails for a single file**,
across all 7,962. The reference reader's own field list documents the same rule
(`version <= 0x0A01006A and not block_type.startswith("bhk")`).

This also settles a second question that had been left open. Two of the three
candidate readings of the earlier "surplus" were "each extra-data entry is 8
bytes" and "there is one extra field when the list is non-empty"; the third
candidate, "nothing is wrong here at all", is the correct one. The documented
4-byte `Ref` array is right and was never changed.

**There is an oracle for the block lengths, and it is already on disk.** The
creation kit is installed on this machine
(`C:\Program Files (x86)\Steam\steamapps\common\Starfield\CreationKit.exe`), but
it turns out not to be needed. Its NIF I/O is the `nifpy`/`pyffi` library, and
that same library is vendored inside the Blender addon already in the tree, at
`build/blender/.../io_scene_niftools/dependencies` (nifgen + pyffi, Python 3.12
is on `PATH`). `external/pynifly` referenced by earlier docs no longer exists:
the empty placeholder has been removed, and reader/decoder is the C++
`NifBlockFile` (with the bundled Blender nifgen still the byte-exact oracle).

The authoritative reader is three lines of Python:

```python
import nifgen.formats.nif as NifFormat
with open(path, "rb") as handle:
    nif = NifFormat.NifFile.from_stream(handle)   # NifFile, not NIFFile
for block in nif.blocks:
    print(type(block).__name__, block.io_start, block.io_size)
```

It parses pre-20.2.0.5 containers - the ones with no size table - and reports
every block's start and length. That is exactly the thing hand-decoding could
only guess at, so the remaining work is a diff against ground truth rather than a
grind. `AGENTS.md`'s claim that `external/pynifly` provides NIF I/O should be
corrected to point at where the code actually is (reader/decoder is the C++
`NifBlockFile`; the ground-truth oracle is the bundled Blender nifgen under
`build/blender/.../io_scene_niftools/dependencies`, which remains the only
place matching old nifly semantics byte-for-byte). `external/pynifly` was an
empty placeholder only; it has since been removed.

**The "surplus word" was a misread byte, not a format quirk.** This entry
previously recorded an unexplained 4-byte surplus in `NiObjectNET`, and three
hypotheses were tried and refuted against the archive trying to explain it. The
oracle shows the real story: in the file in question `num_extra_data_list` is
**2**, not 1, and the two 4-byte refs account for the difference exactly. A single
byte had been read wrong by hand, and every hypothesis built on top of it was
chasing that error. The documented 4-byte `Ref` was correct from the start and
the walker was never wrong here; the per-block length check below is what would
have caught it immediately.

**NiTriStripsData: triangles are implicit.** The walker appended
`num_triangles * 6` bytes of triangle indices. They are not stored - a strip of n
points is n-2 triangles, which is why `num_triangles` equals
`sum(strip_lengths) - 2 * num_strips`. Checked against a real 20.0.0.4 block, the
geometry fields plus the strip fields account for all 76,318 bytes exactly, with
nothing left over; the phantom indices overran the block by 12,624 bytes.
Removing them takes `NiTriStripsData` from 882 failing files to **8**.

**What blocks the walk now.** Blockers are named per type, so this is a
diff-against-the-oracle list rather than guesswork:

| blocker | files |
|---|---|
| `NiBinaryExtraData` | 356 |
| `NiStringExtraData` | 36 |
| `NiMaterialProperty` | 18 |
| `NiTransformData` | 9 |
| `NiTriStripsData` | 8 |
| `NiStencilProperty`, `NiGeomMorpherController`, `NiTexturingProperty` | 2 each |

`NiBinaryExtraData` is two lines of correct layout, so those 356 are again a
*length* error in an earlier block rather than a missing one. The next step is
mechanical: dump the oracle's block boundaries for one failing file, compare them
against the walker's, and fix the first field that diverges.


**PHDA is still unobtainable.** A byte scan of `Oblivion.esm` (265 MB),
`DLCShiveringIsles.esp` and `Knights.esp` found zero `PHDA` subrecords, just as
the Skyrim masters did. The GOTY install does not help the SCEN editor; the
Shivering Isles content is dialogue rather than phase data. Persisting scene
phases still needs a real PHDA sample from a mod.

**Update 2026-10-04 â€” the channel-preserving payload is done.** The
`NiTransformData` codec round-trips shipped files byte-for-byte, the editor now
keeps `NiTransformDataRaw` on each `AnimChannel`, and keyframe edits go through
`channelAddKeyframe`/`channelRemoveKeyframe`/`channelMoveKeyframe`/
`channelSetKeyframeValue` before Save NIF encodes that raw payload. The flat
`TransformKeyframe` path is still available to callers that do not need to
preserve per-channel times or interpolation, but it is no longer the only write
model.

**The game folders are on-demand installs, and that makes the archive tests
flaky.** Individual `.ba2` files flip between resident and evicted between runs
and even between processes launched back to back â€” `QFile::exists` and a direct
`QFile::open` return "cannot find the file" for a path that PowerShell opens
fine a second later. `test_bsaarchive` now warms each archive (a small read
forces the rehydration) and retries before failing, which is what keeps the
suite green while heavy scanning is in progress. Tests that need these files
should use the same helper rather than assuming the file is present, and must
skip rather than fail when the game is absent.

### Beyond Â§9 â€” local CK/tool compatibility gaps

These are additional evidence-backed series discovered from the local install,
separate from the nine required parity series:

- **CK configuration:** **Done 2026-10-06.** `CkConfigInspector`
  (`libs/files/ini/ckconfiginspector.{hpp,cpp}`) provides read-only inspection
  and import for `CreationKit.ini`, `CreationKitPrefs.ini`, `CreationKitCustom.ini`,
  and `EditorColors.xml`. It parses RGBA slot palettes (`Primary`, `Secondary`,
  `Third`, `Fourth`, `Fifth`), exposes resource archive lists (`SResourceArchiveList`,
  `sResourceIndexFileList`, `allArchives()`), display FOV/camera speed, and Papyrus
  paths. Covered by unit tests in `test_ckconfiginspector`.
- **POFX compatibility:** **Done 2026-10-06.** `ParticleBundle`
  (`src/model/tools/particlebundle.{hpp,cpp}`) now supports Starfield's nested typed
  particle bundle schema (`"Data"` -> `"Bundles"` / `"Definition"` -> `"Gravity"` /
  `"Position"` / `"Rotation"` / `"Stacks"`). Handles string-or-number conversion,
  material paths, gravity/velocity vectors, ribbon flags, UV animation, and simulation
  definitions (attractors, turbulence, drag, flipbooks). Tested against synthetic bundles
  and real shipped Starfield `.pofx` files (`Gravity.pofx`, `Point Attractor.pofx`) in
  `test_particlebundle`.
- **Landscape brushes:** **Done 2026-10-06.** `BrushDefinition`
  (`src/model/tools/brushdefinition.{hpp,cpp}`) supports single-object JSON `.lbr`
  files as shipped in Starfield alongside the `brushes` array schema. Infers operation
  modes from boolean flags (`Sculpt`, `Flatten`, `Smooth`, `StampMode`, `BuildUp`,
  `Subtractive`), parses radius/size, strength, falloff profiles, height targets, and
  alpha mask texture paths (`BrushAlphas\Circle.dds`). Tested against synthetic and real
  shipped Starfield brushes (`DefaultBrush.lbr`) in `test_brushdefinition`.
- **Object-window filters:** **Done 2026-10-06.** `ObjectWindowFilter` and `FilterRule`
  (`src/model/tools/objectwindowfilter.{hpp,cpp}`) now support per-rule
  `IsConcatenatedOr` chaining, wildcard pattern matching for `ExactValue` (`*`, `?`),
  and array attribute evaluation with `IsNegative` (correctly checking that no array item
  matches negated rules). Tested against synthetic chaining and real shipped Starfield
  filters (`Loc-Dungeons.filter`, `Planets-Life.filter`) in `test_objectwindowfilter`.
- **Material rules:** **Done 2026-10-08.** `MaterialRuleTemplate`
  (`src/model/tools/materialruletemplate.{hpp,cpp}`) parses the real nested
  `TemplateRules` shape (`Rule{from,to,op}` per material class, regex `From`
  patterns, `Remove`/`Add`/`Move`/`MakeConst` operations), loads
  `RuleTemplates/ShaderModels/*.json` + `Bundles/*.json`, resolves texture slots
  (`Diffuse`, `Normal`, ...), and ships builtin templates
  (1–4LayerStandard, Terrain, Skin, Hair, Eye, Water, Vegetation).
  `MaterialCompiler` resolves slot textures against a texture root and reports
  missing slots; `MaterialEditor` compiles/previews; `MATR` records persist slot
  textures via the `SLTS` subrecord. Verified in `test_materialruletemplate`,
  `test_materialcompiler`, `test_materialrecord`, `test_materialeditor`.
- **AssetWatcher integration:** **Done 2026-10-08.** `AssetToolCliBridge`
  (`src/model/tools/assettoolcli.{hpp,cpp}`) bridges the shipped
  Starfield toolchain (BSFBX-equivalent FBX/NIF flows via AssetTool,
  BSTextureConverter/xtexconv-equivalent TextureTool DDS conversion, xg_xs
  shader compilation, and Starwatcher-style change tracking): per-tool
  candidates are auto-detected through `QSettings` overrides and env vars,
  `runTool` is timeout-safe, `convertTextures` falls back to the internal
  `AssetConverter`, and the Asset Browser exposes Convert to DDS / Package
  Material / Toolchain Status. Verified in `test_assettoolcli` (10 tests).
- **Papyrus toolchain:** **Done 2026-10-06.** `PapyrusCompiler`
  (`src/view/window/papyruscompiler.{hpp,cpp}`) now detects and integrates the
  installed Starfield toolchain (`PapyrusCompiler.exe`, `PCompiler.dll`,
  `PapyrusAssembler.exe`, `PapyrusProject.xsd`) in addition to `pp64.exe`. Adds
  toolchain directory accessors and schema/assembler queries, lowers the binary size
  heuristic to avoid false warnings on dynamically linked compilers, and is tested
  in `test_papyruscompiler`.
- **Mod deployment:** **Done 2026-10-08.** `ModDeploymentResolver`
  (`src/model/tools/moddeploymentresolver.{hpp,cpp}`) consumes the real Vortex
  deployment manifests (game-root `vortex.deployment.json` and Data-folder
  `vortex.deployment.<name>.json` — schema and native-separator relPaths
  grounded on the managed Starfield install) and MO2 `modlist.txt` /
  `profiles/*/modlist.txt` priority lists: deployed vs staged path resolution
  (last enabled mod wins), and per-file link status (hardlink/symlink/
  same-file/distinct via NTFS file ids, matching Vortex's
  `hardlink_activator`). The Mod Manager dialog shows the manifest, method,
  per-file table and an asset resolver. Verified in `test_modmanager`
  (14 tests, including a real-manifest gate that resolves every deployed file
  and confirms the hardlinks on disk).
- **Wwise/FaceFX authoring:** **LipSync pipeline done 2026-10-08.**
  `FuzWriter` (`libs/files/audio/fuzwriter.{hpp,cpp}`) packages `.fuz` voice
  archives (real `FUZE`+version+lipSize+lip+audio form; chunked `LIPF` form
  for lip-only) and round-trips through `FuzParser`; `AudioPipelineTools` now
  drives the shipped Starfield `LipGenerator.exe` with its actual CLI
  (positional wav/text/actor/analysis + `-Language:`/`-OutputFileName:`/
  `-AnimationGroupName:`; the previous Fonix-era `-wav/-out/-data/-rate` form
  is not accepted by the shipped tool) and locates the `Tools/FaceFX`
  actors. The Dialogue (INFO) editor and Sound Editor expose Generate LipSync
  / Package .fuz against a response WAV. Verified end-to-end against the real
  tool (produced `voice.ffxanim` from a real SAPI-rendered WAV) plus
  `test_fuzparser` (9) and `test_audiopipelinetools` (9).
  Still out of scope: Wwise project authoring and FaceFX graph
  evaluation/playback (the §8 runtime boundary), and the `.FACEz` desktop
  blob → packed `__ffx\0` runtime anim transform (no documented mapping; the

  **Done 2026-10-09 (reader, then corrected the same day).** `LipFile`
  (`libs/files/audio/lipfile.{hpp,cpp}`) parses the lip half of a `.fuz` into
  the 16 FaceGen viseme curves, so the viseme data is real data rather than
  opaque bytes. Grounded in real files from the shipped
  `Skyrim - Voices_en0.bsa` and cross-checked against an independent
  decoder. Format: a 24-byte LE header (`version`, `gridSize`, `numCurves`,
  `frames`, `const14`, `first`, `const20`, `u22`) followed by an RLE payload
  (`0x00` + `u16` count = a run of zero bytes; anything else is a literal)
  that expands to float32 curve slots, 33 to a frame. Frame N occupies slots
  [N*33, N*33+33); slots 6..21 of each frame are the 16 visemes in
  `Aah, BigAah, BMP, ChJSh, DST, Eee, Eh, FV, I, K, N, Oh, OohQ, R, Th, W`
  order. Frame time is `(frame + first) / 30`, `first` being a negative
  pre-roll count.

  **What real data showed that the earlier read missed:**

  1. **`gridSize == frames * 132 + 28` holds on all 54 lip-carrying lines,
     zero exceptions.** `gridSize` is derived from `frames`, not independent,
     so the pair is a corruption check on the header: a header that disagrees
     with itself is rejected rather than guessed around.
  2. **The payload does not always start at 24.** Five lines carry one extra
     record-header byte and decode correctly at 25 — a search that assumes 24
     misaligns their grid by one byte. The start offset is therefore searched
     for over [24, 32], ranked by how close the decoded curve count lands to
     the declared grid; a misaligned read runs through the stream and cannot
     come close.
  3. **The "off-by-one rows" reported earlier was a bug, not a quirk.** The
     first implementation computed the grid's leading offset from the payload
     length (`p0 = (6 + 33 - count % 33) % 33`), which is 0 for only 6 of 53
     lines. For the other 47 the whole grid was shifted by up to 32 slots, so
     `visemesAt()` read the wrong curves — and the range assertions could not
     catch it because zeros are always in range. 19 lines also came out one
     row longer than their header declared. Fixing `p0` to 0 and taking `frames`
     as the row count removed both symptoms at once.
  4. **Curves are weights that dip below zero.** All 33 slots per frame carry
     a normalized weight, but generators let them overshoot slightly; the worst
     shipped line reaches -0.066. Consumers that draw a weight must clamp.
  5. **One line in 54 has a truncated payload.**
     `dlc1rv06_dlc1rv06spousetop_000058c7_1.fuz` carries 4064 of the 4851
     curve slots its header declares, while its `gridSize`, its frame count
     and its XWMA duration all agree on 147 frames, and the payload ends in an
     explicit 112-byte zero-run rather than merely stopping early. It decodes
     to 123 live frames plus 24 silent ones. `missingSlots()` reports the
     shortfall so the editor can flag it; the earlier version rejected the line
     outright and lost 84% of a playable animation for nothing.

  **The viseme names are NOT verified and never were.** Attempts to ground
  `kVisemeNames` (Aah, BigAah, BMP, ChJSh, DST, Eee, Eh, FV, I, K, N, Oh,
  OohQ, R, Th, W at slots 6..21):
  - Scanned **30,661 exe/dll/facefx/bin/dat files** across every installed
    Steam and XboxGames tree: not one contains the raw names.
  - No Skyrim Special Edition Creation Kit is installed, so there is no
    Bethesda lip tooling for Skyrim on this machine at all.
  - The only lip tooling present is Starfield's FaceFX set
    (`Tools/LipGenerator/LipGenerator.exe`, `Tools/FaceFX/ffxc.exe`, four
    `.facefx` actors). It is an OC3/FaceFX tool that reads its phoneme map
    from an external actor file and uses a **different vocabulary** — targets
    `tBack`, `tRoof`, `tTeeth`, `JawOnly`, `TongueOnly` with a `SIL`
    silence phoneme — plus 16 *disguised* phoneme names (`Bump`, `Church`,
    `Cage`, `Though`, `Wet`, `Earth`, `Ox`, `Oat`, `New`, `Told`, `Size`,
    `Roar`, `Fave`, `If`, `ShCh`, `PBM`) that lookalike the FaceGen set but
    do not map cleanly onto it. None of this is a Skyrim `.lip` curve table.
  - The curves themselves give **no** corroboration: over 7,932 frames of real
    voice data, no 16-wide slot window is distinguishable from its neighbours
    (dominance declines monotonically from 0.74 at slot 0 to 0.57 at slot 17,
    with no peak at slot 6), and slots 6..21 are the *least* active group
    (mean on-rate 0.088 against 0.122 for slots 0..5). Slot 0 is active on
    26.6% of frames, 2.5x the busiest slot in the claimed viseme window.
  So `kVisemeBase`/`kVisemeNames` are recorded as a **display convention**,
    not a fact, and "Do not invent a viseme table" still stands: nothing in
    OpenCK gates on them, and `value(row, slot)` exposes all 33 slots. To
    settle it, play a known Skyrim line next to its curves, or get a Skyrim CK
    build that ships `LipGenerator.exe` and its FaceFX actor.

  Verified: `test_lipsync` **12 passed** — synthetic header/geometry/timing
  cases (including the shifted payload, the short payload, untrustworthy
  timing, truncated zero-runs, header self-inconsistency and grossly wrong
  frame counts) plus a real-data gate over 60 shipped voice lines: 54
  lip-carrying, 54 decoded, 5 with the shifted payload, 1 truncated, 0
  rejected. Regression sweep green: `test_fuzparser` 9,
  `test_packagesemantics` 12, `test_packagerecord` 7,
  `test_audiopipelinetools` 9, `test_scripteditor` 15,
  `test_obscriptcatalog` 12; `openck` builds clean.

  packed runtime blobs are read-only via `FaceFxAnim`).
### Delivery order and verification boundary

1. Series 1â€“3 first: they can silently corrupt or lose user edits.
2. Series 4â€“6 next: they are prerequisites for normal plugin and asset
   authoring workflows.
3. Series 7â€“9 after the core transactions are reliable.
4. The local executable/tool observations above are evidence for fixtures and
   integration design, not permission to copy CK binaries, assets, or source.
5. Runtime acceptance still requires manual/game-tool validation; the headless
   gates cover format, model, editor-session, and save/undo behavior only.

