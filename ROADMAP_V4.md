# OpenCK v4.0 Unified Roadmap & Gap Audit

**Status:** `v4.0.0-beta` (`M40–M44` Complete)  
**Updated:** 2026-12-26

---

## 1. Unified Vision (Why This Is One Goal, Not a Split Focus)

Bethesda's Creation Kit already exists for deep retail modding. On its own, matching 100% of CK's legacy quirks isn't compelling enough.

OpenCK's **killer value** is combining two tightly linked things into one toolchain:
1. **Play-in-Editor (`F5`) on Real Gamebryo / Creation Engine Formats** — Test a cell, door, road, script, or mod in ~1–2 seconds with real Jolt physics, HKX animation, and zero-Qt `openck_engine.exe`, instead of relaunching a retail game.
2. **An "RPG or Shooter in an Afternoon" Creator Platform** — Clean, built-in game shells (physics, polished HUD, health/mana/fatigue, XP, inventory, dialogue, weapons) + **procedural landscape generation** + **one-click zero-Qt `.exe` export** with zero retail assets required.

Validating compatibility across real Gamebryo/CE2 files directly hardens the exact same loaders, physics, rendering, and scripting that standalone creator games run on.

---

## 2. Current Verified Baseline (`v3.10.0-alpha` @ `3e1a0e5`)

| Area | Status | Notes |
| :--- | :--- | :--- |
| **Zero-Qt Engine (`openck_engine.exe`)** | **Verified** | `~11.6 MB`, `0` `Qt6*.dll` imports; Jolt Physics (MIT), SDL2, OpenGL 3.3, Dear ImGui, Recast/Detour, Lua 5.4.8, Papyrus PEX 3.2/3.9 VM, clean-room `HkxReader`, dynamic OpenAL + `minimp3` + `stb_vorbis`, `bcdec` BC7. |
| **Morrowind (`TES3`)** | **Live verified** | M8–M16 + Parity Fix Packs 1 & 2 (`Seyda Neen`, `Balmora`, `Census`, 3×3 streaming, `LAND`/`LTEX`/`VTEX`, `BODY`/`ARMO`/`CLOT`, `.kf`, `DIAL`/`INFO`/`SCVR`, RPG stats, economy, `MWScript`, `REGN` weather). |
| **Skyrim SE (`TES5`)** | **Live verified** | M17–M21 + M29–M30 + M34–M35 (`Skyrim.esm`, 39 lazy LZ4 BSAs, `bsVersion 100` `BSTriShape`, 33×33 `LAND` + `ATXT`/`VTXT`, FaceGen/hair tint, `PACK`/`XESP` AI, `14,026/14,026` `.pex`, GPU BC1–BC7 compression `4.77×` less RAM / `8.3×` faster, 6-hold travel benchmark `1.46 GB` peak). |
| **Oblivion (`TES4`), FO3, FNV, Skyrim LE** | **Synthetic verified** | M37: `BSA v103`, `NIF 20.0.0.5/bs11`, `20.2.0.7/bs34/bs83`, 20B/24B ESM headers, `OwnershipGuard` exits `2` on unowned masters. |
| **Fallout 4 (`FO4`)** | **Synthetic verified** | M38: lazy `BA2 v1` (`GNRL`/`DX10`), `NIF bsVersion 130`, `PEX 3.9` structs. |
| **Starfield (`SF`)** | **Partial live + synthetic** | M39: live `CreationKit - Shaders.ba2` (`v2`, `109.96 MB`), synthetic `v3` raw LZ4, CE2 `.mesh` reader, `TranslateHknpPhysicsSystem` wired. |
| **Play-in-Editor (`F5`) & Creator Tools** | **Verified** | M22–M28: `.esp` mod overlays, `PieController` subprocess + exit-pose camera return, live Jolt ragdolls, New Worldspace Wizard (`TES3`/`TES5`), heightmap import, seam-stitched brushes + undo/redo, bi-directional door linker, foliage scatter, road painter, NavMesh overlay, distant LOD ring, zero-Qt standalone export (`test_creator_e2e`). |
| **`TES3 → TES5` Migration Tool** | **Verified** | M31–M33: `2×2` `LAND` split, objects, `XTEL` doors, `PACK`/`PKID` AI, `QUST`/`DIAL`/`INFO`/`CTDA`, `MWScript → .psc`, static custom NIF upgrade (`4.0.0.2 → 20.2.0.7`), wizard UI + `migration_report.json`. |
| **Security & Reliability Audit** | **Verified** | M36: shared zero-Qt `ownershipguardcore`, full-header streaming scan, `HKCU` bypass removed, `QSaveFile` atomic writes, path-traversal checks, `Loader` race fix, AppData fallbacks. |

*Explicitly parked out of scope:* **Fallout 76** (multiplayer/hosting is massive scope creep for now).

---

## 3. Honest Inventory of What Is Left

### A. Real-Asset & Rendering Gaps
- **No real-asset end-to-end validation** for Oblivion, FO3, FNV, Skyrim LE, Fallout 4, or base Starfield (`Starfield.esm` not installed locally — only CK is present).
- **Starfield `.mesh` / `BSGeometry` wiring:** `MeshReader` parses `.mesh` standalone, and `Ba2Reader` reads `v2`/`v3`, but `GameWorld` does not yet automatically resolve `BSGeometry → geometries/<hash>.mesh` during a full cell load.
- **No normal mapping (`_n.dds`, BC5) in `GlRenderer`:** Engine currently renders diffuse + vertex color + sun + point lights + shadows + fog. Normal mapping is the single biggest visual upgrade per line of code.
- **No Skyrim SE `.xwm`/`.fuz` audio decoding:** Morrowind MP3/WAV/OGG works; Skyrim voice/music streams are currently silent.
- **No automated golden-image visual regression test** in CTest to catch subtle shader/DDS regressions automatically.

### B. Physics, Gameplay & Havok-Replacement Gaps
- **Live ragdoll on *real* dying SSE & Morrowind NPCs** hasn't been automated end-to-end (99-bone SSE mapping verified in M29; collapse verified on synthetic rig in M24).
- **Dropped item / door physics polish:** `DropItem` uses box bounds rather than actual convex hulls; local swinging doors can clip fast-moving actors.
- **Clean built-in RPG & Shooter shells:** Existing starter templates are minimal; creators need a cohesive, polished default game shell with clean UI for health/magicka/stamina, XP/level-up, inventory, quests, dialogue, weapons, ammo, and menus.

### C. Editor UX, Cleanup & Packaging Gaps
- **Stale `openck_player` code & UI hooks:** Still exists in the repo alongside `openck_engine.exe` — needs retiring/removing so there is one unambiguous runtime.
- **First-run Welcome Hub:** New users should see clear top-level choices (*Open Mod*, *New Standalone Game*, *Migrate TES3 → TES5*) instead of hunting in menus.
- **Procedural Landscape Generator:** Creators can currently sculpt, import heightmaps, scatter props, and paint roads — they cannot yet click **"Generate Terrain"** (biome preset, hills/mountains, water/rivers, auto-road, auto-forest/rocks, auto-NavMesh) to get a playable landscape in seconds.
- **PIE polish:** Dedicated PIE Console tab for live engine stdout/stderr, better launch/staging feedback, and graceful Windows shutdown instead of relying on timed `kill()`.
- **Downloadable Release `.zip`:** Recent `v3.x-alpha` prereleases are source tags only; users need a ready-to-run **Windows portable `.zip`** (Qt 6 editor + zero-Qt `openck_engine.exe` + Blender 4.2.5) attached to GitHub releases.
- **Full unfiltered CTest rerun** has not been run since M34 (`203/203` at `6d77832`).
- **`THIRD_PARTY_LICENSES.md`** should consolidate attribution for every vendored/fetched dependency (`Jolt` MIT, `SDL2` zlib, `ImGui` MIT, `Lua` MIT, `Recast/Detour` zlib, `minimp3` CC0, `bcdec` MIT/Unlicense, `stb_vorbis` PD, `zlib`, `LZ4`).

### D. Questions to Keep Exploring (Future-Proofing)
1. **Multi-mod load order & ESL light plugins:** `EsmReader::LoadWithOverlay` handles master + 1 `.esp` patch. How should 3–10 overlapping `.esp`s and `.esl` files resolve conflicts?
2. **Save-file schema versioning:** How do saves from a creator game built on `v3.10` migrate cleanly when the engine updates to `v4.0`?
3. **Asset pipeline for non-artists:** Built-in procedural/CC0 starter kit (rocks, trees, roads, buildings, weapons, icons) so an afternoon RPG doesn't look like grey boxes.
4. **Install auto-detection polish:** Sync `filepaths.hpp` multi-drive `XboxGames` scanning with `ownershipguardcore.cpp` and optionally add Epic Games Store manifest discovery.
5. **What defines "v4.0 Public Beta"?** Suggested bar: downloadable portable `.zip` + normal maps + procedural terrain + polished RPG/shooter shell + 10+ stress cells audited + `THIRD_PARTY_LICENSES.md` + full unfiltered CTest 100% green.

---

## 4. Roadmap (`M40–M44`) — Status

| Milestone | Theme | Status | Key Deliverables |
| :--- | :--- | :--- | :--- |
| **M40** | **Stress-Test, Asset Rendering & PIE Soak** | **Done (`601ad25`)** | • 10/10 real Skyrim SE & Morrowind stress cells (`model_errors=0`, `leaked=0`), 7/7 real `1280×720` GL screenshots (`0.00%` magenta).<br>• Fixed Skyrim SE unarmed combat bug (`rpgRules` gate).<br>• Automated live dying SSE 99-bone ragdoll (`GuardRiverwoodImperialRef2`) + 10× PIE soak (`test_engine_m40`). |
| **M41** | **Visual Leap, Licenses & Portable Release** | **Done (`10ebe2f`)** | • BC5 normal maps (`_n.dds`) + screen-space TBN & Blinn-Phong specular in `GlRenderer` (`318` compressed GPU textures on Riverwood, `194.8 fps`).<br>• Added `THIRD_PARTY_LICENSES.md`.<br>• Shipped `v3.11.0-alpha` portable Windows `.zip` with patched **Blender 4.2.5 LTS + NifTools** verified under isolated `PATH`. |
| **M42** | **Procedural Landscape Generator** | **Done (`516d3d0`)** | • `World → Generate Procedural Landscape…`: 4 biome presets (`TemperateValley`, `AlpinePeaks`, `DesertAshland`, `CoastalIsland`), seeded fBm + ridged noise, hydraulic-lite + thermal erosion, river/coast shaping, biome `VCLR` + `ATXT`/`VTEX`, auto-POIs + road, filtered scatter, instant NavMesh bake, atomic undo/redo on TES5 & TES3 (`test_procedurallandscape`). |
| **M43** | **Clean Built-In RPG & Shooter Game Shells** | **Done (`cb40abb`)** | • Added 6 clean outdoor procedural NIFs (`pine_tree`, `boulder`, `lantern_post`, `cover_barrier`, `rock_spire`, `sci_pylon`) and wired procedural landscapes into Fantasy RPG & Sci-Fi Shooter templates (TES5 & TES3).<br>• Polished RPG (gold) & Shooter (cyan) engine HUDs with 8-way compass, clock, active objective banner, color-coded vitals, and ammo/reload readout.<br>• Caught & fixed `LandRecord::load/save` `VHGT` `×8`/`÷8` height-offset bug via visual QA (`test_m43_game_shells`). |
| **M44** | **First-Run Hub, Retire `openck_player` & `v4.0.0-beta`** | **Done** | • 3-button Welcome Hub (*Open Mod / Plugin*, *New Standalone Game*, *Migrate TES3 → TES5*).<br>• PIE Console toolbar (`Clear` / `Stop PIE`, monospace output) + graceful Windows `WM_CLOSE` stop in `PieController`.<br>• Retired legacy `openck_player.exe` target & `GamePlayerWindow` hooks — zero-Qt `openck_engine.exe` is the single runtime.<br>• Full unfiltered CTest pass + `v4.0.0-beta` portable release with bundled Blender 4.2.5 LTS. |

*(Backlog after `v4.0.0-beta`: `.xwm`/`.fuz` Skyrim audio decoders, Starfield `BSGeometry → .mesh` full cell loading, multi-mod `.esp`/`.esl` load-order UI, save-schema migration, and real-asset validation of Oblivion/FO3/FNV/FO4/Starfield once installs are available.)*

---

## 5. Roadmap (`M45–M49`) — `v4.1` Status

| Milestone | Theme | Status | Key Deliverables |
| :--- | :--- | :--- | :--- |
| **M45** | **Engine Visuals** (Track A) | **Done (`0c7f062`)** | Procedural sky/haze/ACES tonemap, NPC texture fixes, synthetic golden-frame regression test (`test_engine_m45_render`, 96 checks; live Riverwood ~800 fps). |
| **M46** | **Audio** (Track B) | **Done (`7f815d7`)** | Zero-Qt `.fuz` / `.xwm` decoder, procedural SFX synthesizer (`test_engine_m46_audio`, 134 checks, incl. live Skyrim `.fuz` decode). |
| **M47** | **Procedural Textures + FO4/Starfield readers** (Tracks C, D) | **Done (`4aa9429`, `090460c`)** | Tileable terrain diffuse + normal DDS for starter worlds (`test_proceduraltextures`); `MaterialReader`, `BtdReader`, Starfield `.mesh` bridge, multi-mod `LoadWithOverlays` (`test_engine_m47_fo4_sf`, 102 checks). |
| **M48** | **Havok TAG0 + Legacy NIF** (Track E) | **Done (`6d7bf1d`)** | Havok TAG0 tagfile parser, FO4 `BSSkin::Instance`, expanded Oblivion NIF walker (`test_engine_m48_hkx_nif`, 118 checks). |
| **M49** | **Hardening** (Track F) | **Done (`540f5f5`, `77a9a91`)** | Save schema v2 migration, Win32 crash handler, Unicode path audit (UTF-8 fixes), Blender round-trip audit (`test_m49_hardening`). |
| **v4.1 integration** | CMake wiring + fixes | **Done (`77a9a91`)** | Fixed `EsmPlugin::Format` enum collision (`Fallout4`==`Oblivion`, `Starfield`==`Fallout3`), UTF-8 path crash, Jolt init in golden-frame test. 16-test gate 16/16. |

### Known open items from v4.1 QA
- **Blender round-trip audit** reports `import_ok=0 export_ok=0` on starter NIFs (error string being captured).
- **Riverwood:** spiky white mesh artifact at the right edge; NPC shadows slightly dark.
- **Pre-existing warnings:** `GameSession.cpp` C4458/C4457/C4996 (`_wgetenv`).
- **Real-asset validation** still missing for Oblivion, FO3, FNV, Skyrim LE, FO4 and base Starfield (synthetic only).

---

## 6. Creation Kit Feature Gap List (candidates for `M50+`)

Context: modding existing games is secondary (the Creation Kit exists); gaps below matter mostly where they help creators build their own RPG/shooter scenes and where they give OpenCK a compelling reason to be used.

1. **`SCEN` scene editor** — phase/actor timeline editor. `PHDA` layout is unverified, so scenes are currently a read-only raw viewer (`objectwindowdialog.cpp` ~L587–611). Playing scenes in the engine is a key validation target.
2. **Specialized record editors** — `EFSH`/`IMGS` use a raw hex widget; `WEAP`/`ARMO`/`ALCH`/`SPEL`/`MGEF`/`ENCH`/`PERK`/`SHOU`/`LVLI`/`LVLN`/`CONT`/`LIGH`/`FURN`/`DOOR`/`LGTM`/`IMAD`/`CLMT`/`CAMS` use the generic form dialog.
3. **Weather/lighting preview** — `WeatherLightEditor` edits `GMST`/`GLOB`, not live `WTHR`/`LGTM` preview.
4. **Render-window gaps** — Havok "Run Sim" using Jolt, direct 3D navmesh vertex editing (navmesh editor is table-based), room bounds/portals/occlusion planes, FO4/Starfield precombine/previs.
5. **NPC FaceGen export** (CK Ctrl+F4).
6. **FO4/Starfield authoring** — world builder and procedural landscape currently target TES3/TES5 only.
7. **Live Papyrus debugging** against `PexVm` during F5 (the current debugger parses `.psc` only).

---

## 7. Tracked Open Defects & Validation Debt (post-`v4.1.0-beta`)

### Rendering defects (open)
| ID | Defect | Where seen | Suspected area | Done when |
| :--- | :--- | :--- | :--- | :--- |
| **R-1** | **Riverwood white spike artifact** — spiky white mesh at the right edge of the frame. | `openck_engine.exe --cell Riverwood` screenshot (`1280x720`, v4.1 visual QA). | Unknown. Candidates: a malformed or degenerate mesh, bad skin or vertex data, or an unlit or untextured fallback material. | Identify the offending REFR/NIF, fix it, and add a pixel-region or golden-frame regression check. |
| **R-2** | **Dark NPC shadows** — NPC shadows render noticeably darker than the surrounding lit scene. | Riverwood NPCs, v4.1 visual QA. | Shadow bias/intensity or ambient term in `GlRenderer` shadow pass on skinned meshes. | Shadow intensity matches static-mesh shadows, with a before/after screenshot and a luminance assertion in `test_engine_m45_render`. |

### Compatibility validation status (updated post-M56)
Live validation was run against real local installs on `C:\XboxGames` and `F:\XboxGames` (`openck_engine.exe --screenshot`). No retail files were copied into the repo.

| Title | Status | Live result / still needed |
| :--- | :--- | :--- |
| Morrowind (`TES3`) | **Live verified** | `Morrowind.esm` (76.1 MB) — live cells, screenshots, stress cells, `model_errors=0`, `leaked=0` |
| Oblivion (`TES4`) | **Live verified** | `Oblivion.esm` (264.6 MB) — **`EXIT=0`**, `XPAichan01` **76 models** (60,208 verts / 61,516 tris), **102 compressed DDS** (46.6 MB), 431/639 refs, 393 static + 1 dynamic Jolt bodies, `grounded=1`, `829,330/921,600` lit pixels, `1,383.8 fps`, 891.1 MB RAM |
| Skyrim SE (`TES5`) | **Live verified** | `Skyrim.esm` (238.2 MB) — Riverwood R-1 (`Thicket01` texture refcount eviction) & R-2 (ambient/shadow fill) fixed, `872,316/921,600` lit pixels, `1,079.2 fps` |
| Fallout 3 | **Synthetic verified** | No local install; synthetic 24-byte ESM, BSA v104, NIF bs34 |
| Fallout: New Vegas | **Synthetic verified** | No local install; shares FO3 path |
| Skyrim LE | **Synthetic verified** | No local install; shares SSE path, BSA v104 |
| Fallout 4 | **Live verified** | `Fallout4.esm` (315.5 MB) — **`EXIT=0`**, `CroupManor01` `model_errors: unique=0`, **180 models** (140,508 verts / 114,396 tris), **184 compressed DDS** (178.9 MB), 342/403 refs, 293 static + 31 dynamic Jolt bodies, `grounded=1`, `827,991/921,600` lit pixels, `541.1 fps`, 1,213.2 MB RAM |
| Starfield | **Live verified (static/PBR)** | `Starfield.esm` (1,389.6 MB) — **`EXIT=0`**, `model_errors: unique=0`, 0 DXGI errors. `NewAtlantisSpaceport`: **956 models** (2.16M verts / 2.17M tris), **670 compressed DDS** (838.1 MB, incl. `BC5_SNORM` + roughness/emissive), 3,433 static + 293 dynamic Jolt bodies, `grounded=1`, `918,349/921,600` lit pixels, `126.5 fps`. `CityNewAtlantisLodgeInt`: **1,159 models** (3.48M tris), 5,081 static + 398 dynamic Jolt bodies, `grounded=1`. |

### M50–M56 Summary
- **M50 (`8a14e94`):** Fixed Riverwood white spike (**R-1**), dark NPC shadows (**R-2**), `GameSession.cpp` warnings, and zlib `SKIP_INSTALL_ALL` install prefix.
- **M51 (`5dc7960`):** Verified TES5 `SCEN` layout across 1,706 `Skyrim.esm` records; implemented `ScenData`/`ScenEditorWidget` and zero-Qt `EsmScene` parsing + playback (`1,697` with phases, `1,696` with actors, `1,690` with actions).
- **M52 (`5dc7960`):** Implemented structured `IMGS` and `EFSH` editors and live `WTHR`/`LGTM` `AtmospherePreviewWidget` in `WeatherLightEditor`.
- **M53 (`c3059c8`):** Added Jolt-backed `ViewportSim` (`openck_physics`), `FaceGenExporter` (`Ctrl+F4`), `RoomBoundTool`, `NavMeshVertexEdit`, and viewport toolbar buttons (`Run Sim`, `Reset Sim`, `Room Bound`).
- **M54 (`028fdae`):** Added zero-Qt `PexVm` live debug hooks (breakpoints, stepping, locals, stop) and `PapyrusDebugger` localhost `127.0.0.1:20548` attach UI. *(Localhost-only editor ↔ PIE IPC, not multiplayer.)*
- **M55 (`b060e57`):** Added `Fallout4` and `Starfield` `WorldspaceFormat` entries and `PrecombineBuilder` (precombine clusters + previs visibility JSON).
- **M56 (`e64e54d`..`73aba61`):** Multi-drive `XboxGames` discovery (`ownershipguardcore.cpp`), VMAD v6+ & Starfield optional `REFR DATA` (`EsmReader.cpp`), FO4 Next-Gen BA2 v7/v8 + `.bgsm` dev-prefix stripping, OG Oblivion `20.0.0.5` `bhkRigidBody`/`bhkSimpleShapePhantom` offsets, Starfield CE2 `bsVersion 173` (`BSGeometry` → `.mesh` + local transforms), `StarfieldCdb` (`materialsbeta.cdb`), `BC4_SNORM`/`BC5_SNORM` (DXGI 81/84), and PBR roughness/emissive shader maps.

---

## 8. Starfield Living Scene Roadmap (`M57–M63`) — Complete

**North Star:** Spawn into a Starfield scene (`NewAtlantisSpaceport` / `CityNewAtlantisLodgeInt`) as a **real rigged character**, surrounded by **other real rigged characters moving and acting naturally**.

| Milestone | Theme | Status | Verified Result |
| :--- | :--- | :--- | :--- |
| **M57** | **Starfield Terrain (`BTD`) & Clean Texture Logs** | **Done (`782ca25`)** | `terrain/newatlantis.btd` wired via `BtdReader` (`9/9 terrain_cells`, +9 Jolt bodies); elevated city spawn fixed; guessed `_color` → `_normal` warnings silenced (`74 → 5`). |
| **M58** | **Starfield Full PBR Shading (`materialsbeta.cdb`)** | **Done (`38a135c`)** | Dedicated `GL_TEXTURE4..8` PBR units (`rough`/`metal`/`ao`/`emissive`/`opacity`, fixing unit-3 `uShadowMap1` collision); `alphaBlend` on opacity maps; 8-hop `StarfieldCdb` inheritance (`670 → 877` textures, `1.04 GB`). |
| **M59** | **Starfield Native Skeletons & Character Skinning** | **Done (`a9adaa1`)** | `CharacterAssembly` searches `ba2Archives`; `ParseSseSkeleton` raised to `256` bones (GPU palette kept at `128`); unnamed helper node fallback (`child=117`, `human=116`, `minibota=5`, `modela=6`). |
| **M60** | **Starfield Character Equipment, Heads & Player Avatar** | **Done (`3b0afdb`)** | `ResolveModelExternalRefs` in `LoadPartModelIndex`; PBR slots copied in `AppendSkyrimShape`; `ba2Archives` passed to `CreateSkinnedModelMesh`; DXGI `28`/`29` RGBA8 face textures (`assembled=42 fallback=0`, `951` textures / `1.20 GB`). |
| **M61** | **Starfield Animation & Locomotion** | **Done (`2bfe07c`)** | Audited `Starfield - Animations.ba2` (`47,162` `.af`/`.rig`/`.afx`/`.agx`, `0` `.hkx`); synthesized bind-pose-relative procedural `idle`/`walk`/`attack`/`dead` clips on all 4 native skeletons (`idle=1 walk=1 attack=1 dead=1`). |
| **M62** | **Starfield AI Packages, NavMesh & Locomotion** | **Done (`22b114f`)** | Verified `Starfield.esm` (`PACK=3,548`, `NAVM=56,576`, `NPC_=7,131`, `ACHR=9,530`); widened exterior patrol snapping (`2.5m`/`3.5m`); added `Sandbox` patrol + interior locomotion stepper (mannequins frozen); live 90-tick `ai_verify`. |
| **M63** | **Living New Atlantis End-to-End Scene Gate** | **Done** | • `NewAtlantisSpaceport`: `EXIT=0`, `model_errors=0`, `terrain_cells=9`, `navmesh_baked=1`, `with_packages=7 moved=7 max_disp=3.600m`, `assembled=42 fallback=0`, `951` textures (`1.20 GB`), `82.6 fps`, `4,479.5 MB` RAM.<br>• `CityNewAtlantisLodgeInt`: `EXIT=0`, `model_errors=0`, `with_packages=9 moved=9 max_disp=3.600m` (mannequin frozen), `assembled=10 fallback=0`, `1,691` textures (`2.05 GB`), `62.3 fps`, `4,053.9 MB` RAM.<br>• `test_engine_m47_fo4_sf`: `102/102`; zero-Qt `openck_engine.exe` (`0` `Qt6*.dll` imports). |

### Honest Tech Debt & Omissions (Post-M63)
1. **No real `.mesh` vertex bone-weight skinning yet:** Starfield `.mesh` skin weight/index streams aren't decoded, so assembled NPCs bind unskinned parts to the root bone rather than deforming limbs per bone.
2. **No native `.af` / `.rig` / `.afx` / `.agx` animation decoder:** M61 uses procedural bind-pose-relative `idle`/`walk`/`attack`/`dead` clips instead of Starfield's proprietary binary animation format.
3. **No real `PACK` / `NAVM` / `VMAD` v6+ script execution in Starfield:** M62 falls back to `Sandbox`/`Patrol` loops rather than parsing and executing Starfield's native `PACK` schedules, `VMAD` v6+ Papyrus scripts, or pre-authored `NAVM` meshes.
4. **No interior NavMesh baking on The Lodge:** `CityNewAtlantisLodgeInt` reports `navmesh_baked=0`, so indoor NPCs use the flat fallback stepper without obstacle avoidance (can walk through furniture/walls).
5. **No real-time `BTD` terrain texturing:** Starfield `BTD` terrain renders vertex-colored green without sampling the 7 `LTEX` ground splat layers (`textured_terrain_shapes=0`).
6. **No third-person player avatar mesh or `SCEN` playback in Starfield:** `Starfield.esm` reported `SCEN=0` under the TES5 `GRUP` layout check (needs CE2 scene container check).
7. **Always-on 90-tick `ai_verify` inside `--screenshot`:** Runs on every screenshot invocation (~2–3 s overhead on large scenes) — should be gated behind an explicit `--ai-verify` flag.
8. **High memory footprint & partial mip/texture budget pressure:** `CityNewAtlantisLodgeInt` uses `4.05 GB` RAM / `2.05 GB` GPU textures (`evicted=159`), and `NewAtlantisSpaceport` uses `4.48 GB` RAM (`1.20 GB` GPU textures).
9. **No automated Starfield CTest regression target:** M57–M63 were verified live against the local retail install (no retail bytes committed); synthetic regression tests for `StarfieldCdb`, `BC4_SNORM`/`BC5_SNORM`, `DXGI 28/29`, and `BSGeometry` local transforms should be added.

---

## 9. Whole-Game Starfield Parity Roadmap (`M64–M72`)

**Scope Rule:** Every milestone below must work generically across **any** Starfield cell, interior, exterior worldspace, NPC, or scene — never special-cased to New Atlantis.

| Milestone | Theme | Debt # | Scope & Done When |
| :--- | :--- | :---: | :--- |
| **M64** | **`--ai-verify` Flag & Starfield Synthetic CTest Suite** | #7, #9 | Gate the 90-tick `ai_verify` probe behind an explicit `--ai-verify <ticks>` CLI flag (restoring clean, fast `--screenshot`). Add `test_engine_m64_sf_parity` covering `StarfieldCdb` (8-hop inheritance + PBR slots), `BC4_SNORM`/`BC5_SNORM` (`81`/`84`), `DXGI 28/29`, `BSGeometry` local transforms, and `BtdReader` downsampling with synthetic fixtures. |
| **M65** | **Native `.mesh` Vertex Bone-Weight Skinning** | #1 | Decode CE2 `.mesh` bone-index and bone-weight streams in `MeshReader` and wire them into `CharacterAssembly` / `NifShapeSkin` across all Starfield human, child, creature, and robot rigs so limbs deform per bone instead of binding rigidly to the root bone. |
| **M66** | **Native `.rig` / `.af` / `.afx` / `.agx` Animation Decoder** | #2 | Replace M61's procedural clip fallback with clean-room decoding of Starfield's `.rig` skeleton bindings, `.af` animation tracks, and `.afx`/`.agx` state graphs from `Starfield - Animations.ba2` for any actor rig. |
| **M67** | **General Starfield Interior NavMesh Baking** | #4 | Fix interior Recast/Detour baking (`navmesh_baked=0`) across Starfield interiors (collision-backed filtering, dynamic tile/bound sizing, multi-story floor support) so indoor NPCs path around walls and furniture instead of walking through them. |
| **M68** | **Native Starfield `PACK`, `NAVM` & `VMAD` v6+ Execution** | #3 | Parse and execute Starfield's real `PACK` schedules, pre-authored `NAVM` meshes (`56,576` records), and `VMAD` v6+ Papyrus script bindings/properties across all NPCs, replacing `Sandbox`/`Patrol` fallback loops with authentic AI behavior. |
| **M69** | **`BTD` Terrain `LTEX` Ground Splat Texturing** | #5 | Resolve `BtdReader` `ltexFormIds` + per-sample texture indices to `StarfieldCdb` / `Textures*.ba2` diffuse/normal maps across any planetary worldspace so exterior terrain renders textured (`textured_terrain_shapes > 0`) instead of vertex-colored green. |
| **M70** | **Third-Person Player Avatar & CE2 `SCEN` Playback** | #6 | Spawn a real rigged/textured third-person player avatar mesh on Starfield (using the native skeleton + skinning) and inspect/wire Starfield's CE2 `SCEN` record container layout so authored scenes play back generically. |
| **M71** | **Memory, Streaming & GPU Texture Budget Optimization** | #8 | Reduce Starfield RAM and GPU texture eviction pressure (currently `4.05–4.48 GB` RAM, `1.20–2.05 GB` GPU textures, `evicted=98–159`) via streaming mip/resolution caps, PBR texture deduplication, and unused asset pruning across dense cities and interiors. |
| **M72** | **Whole-Game Multi-Scene End-to-End Gate** | All | Verify multiple distinct Starfield scenes — **not just New Atlantis** (e.g. `NewAtlantisSpaceport`, `CityNewAtlantisLodgeInt`, plus other cities/interiors such as Akila City, Cydonia, Neon, or orbital stations) — all passing with `model_errors=0`, `unique_dxgi_errors=0`, real skinning, obstacle-avoiding navmesh AI, textured `BTD` terrain, `leaked=0`, and zero-Qt `openck_engine.exe`. |

### Known Tech Debt (Post-M68)
- Full Papyrus `VMAD` v6 `Struct`/`Var` (`propType` 6/7/17) script bytecode execution on NPCs is not implemented; `VMAD` v6 `Object`/`String`/`Int`/`Float`/`Bool`/`Array` properties parse cleanly.
- Non-ref `PACK` location types (e.g. cell/editor-loc/keyword `PLDT` types) still fall back to `Sandbox`/`Patrol` on the real `NAVM`.
- `FindExteriorCell(sc.gridX, sc.gridY)` does not yet filter by `worldspaceFormId` when collecting streamed exterior `NAVM`s (harmless on New Atlantis where `BTD` terrain bridges outside the 44 loaded town `NAVM`s).

### Known Tech Debt (Post-M69)
- Splat transitions are currently hard per-quad (`32×32` grid) grouped by dominant texture (`rawTex & 0x7`) rather than smooth per-pixel alpha-blended multi-layer terrain splatting.
- Minor C4457 shadow warning (`info` hides parameter `info`) in `openck/engine/render/GameWorld.cpp:1320`; no errors.
- `test_engine_m64_sf_parity` was not extended with a synthetic `BtdReader::LoadCellQuadrantLtex` check (verified live on `NewAtlantisSpaceport`).

### Known Tech Debt (Post-M70)
- The player avatar currently reuses an assembled human rig present in the cell rather than loading a dedicated player-customization preset from `0x00000007` (`Player` `NPC_`), and is positioned at `spawnPosition` at load time (continuous per-frame camera-mode sync for toggling 1st/3rd person view is still future polish).
- Starfield `SCEN` records are now parsed into `EsmPlugin::scenes` across all 7,613 records, but active in-world `SCEN` playback/camera cuts are not triggered automatically during `--screenshot`.
- Loading all 7,613 `SCEN` records increased `CityNewAtlantisLodgeInt` cold load time (3m32s vs ~43s prior) — a clear candidate for lazy offset indexing or trimming in **M71**.

### M72 Whole-Game Multi-Scene Gate Results (`M64–M72` Complete)

| Scene | World / Type | Exit | Time | `NAVM` (polys) | AI Moving | Player Avatar | Characters | Textured Terrain | GPU Tex (evict) | `model_errors` | Lit Pixels | FPS | RAM |
| :--- | :--- | :---: | ---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | ---: | ---: |
| `CityNewAtlantisLodgeInt` | Jemison Interior | `0` | `131.3s` | `3` (`286`) | `9/9` (`4.20m`) | `116b` ok | `10` (`fb=0`) | n/a (`0`) | `1,401 MB` (`141`) | `0` | `449,437` | `66.1` | `3,987 MB` |
| `NewAtlantisSpaceport` | Jemison Exterior | `0` | `117.6s` | `44` (`2,249`) | `7/7` (`3.05m`) | `116b` ok | `42` (`fb=0`) | **`60`** | `830 MB` (`87`) | `0` | `800,531` | `60.5` | `4,601 MB` |
| `CityAkilaCityTheRock` | Akila Interior | `0` | `98.7s` | `1` (`198`) | `20/20` (`3.21m`) | `116b` ok | `20` (`fb=0`) | n/a (`0`) | `1,062 MB` (`174`) | `1` | `527,961` | `82.6` | `4,054 MB` |
| `CityAkilaSpaceport01` | Akila Exterior | `0` | `89.9s` | `49` (`1,867`) | `7/7` (`3.08m`) | `116b` ok | `23` (`fb=0`) | **`76`** | `828 MB` (`88`) | `0` | `849,004` | `62.6` | `4,350 MB` |

- Synthetic CTest regression gate: `test_engine_m64_sf_parity.exe` → **`66/66 checks passed`**.
- Zero-Qt check: `dumpbin.exe /dependents .\build\bin\RelWithDebInfo\openck_engine.exe` → **`QT_DEPS=0`**.

---

## 10. Editor/Engine Zero-Qt Reader Unification (`M73–M77`)

**Direction:** Migrate strictly one way (`openck/src/` → zero-Qt `engine/io/`) so both `openck` and `openck_engine.exe` share a single C++ reader stack with 100% parity by construction. Qt remains strictly a thin UI shell.

| Milestone | Scope | Done When |
| :--- | :--- | :--- |
| **M73** | **Parity Audit & Gap Matrix** | Read-only diff comparing each Qt reader against its `engine/io/` counterpart (`MatFile` vs `MaterialReader`, `btdfile`/`btdterrain` vs `BtdReader`, `AssetResolver` vs `BsaReader`/`Ba2Reader`, `NIF`/`.mesh`/`ESM`). Concrete checklist of every gap recorded in `ROADMAP_V4.md`. |
| **M74** | **Unify Materials & Texture Budget** | Port remaining `MatFile` features (`Tools/ContentResources.zip` JSON `.mat`, flat-color `.mat` tint/color) into zero-Qt `engine/io/MaterialReader`, raise the `512 MB` texture cache budget in `GlRenderer.hpp` to eliminate Starfield eviction churn, and wire the Qt editor to call `engine/io/MaterialReader`. |
| **M75** | **Unify `BTD` Terrain & Splat Blending** | Compare `btdfile.cpp` / `btdterrain.cpp` against `BtdReader.cpp`, add smooth multi-layer terrain blending (closing post-M69 hard-quad debt), and route the editor terrain preview through `engine/io/BtdReader`. |
| **M76** | **Unify `BSA`/`BA2`/`NIF`/`Mesh`/`ESM` Loaders** | Port remaining record/field gaps from M73 into `engine/io/`, and switch the editor's `AssetResolver` / viewport loading to call `engine/io/` with thin `QString` ↔ `std::string` wrappers only at the UI edge. |
| **M77** | **Shared Parity Gate** | Expand `test_editor_engine_parity` + `test_engine_m64_sf_parity` to assert identical results across `openck` and `openck_engine.exe`, verify live PNG screenshots across all 4 Starfield scenes (Akila + New Atlantis), and confirm `QT_DEPS=0` on `openck_engine.exe`. |

### M73 Parity Audit & Gap Matrix (`libs/files/` + `src/model/tools/` vs zero-Qt `engine/io/`)

| Domain | Qt Reader (`openck/libs/files/` / `src/model/tools/`) | Zero-Qt Reader (`openck/engine/io/`) | Gaps to Port → `engine/io/` | Already Ahead in `engine/io/` |
| :--- | :--- | :--- | :--- | :--- |
| **Starfield Materials & CDB** | `libs/files/nif/matfile.hpp` + `matdatabase.hpp` | `engine/io/MaterialReader.{hpp,cpp}` (`StarfieldCdb`) | 1) **`baseTint()`** — painted/flat-color materials (e.g. `Vase_Ceramic.mat`, `SoapDispenser02_Soap01.mat`) carry paint colour without a `_color.dds` map; 2) **Slot 7 `_color` fallback** for unlit/emissive-only materials (`GlowDecal_*`, 879 entries); 3) Optional **`Tools/ContentResources.zip`** JSON `.mat` fallback when CK is installed; 4) Raise `512 MB` `kDefaultTextureCacheBudgetBytes` in `GlRenderer.hpp` (`72–174` evictions) | Bidirectional `mParents` + `mChildren` BFS (commit `7c2c530`), full PBR slots (`_rough`/`_metal`/`_ao`/`_emissive`/`_opacity`) |
| **Starfield `BTD` Terrain** | `src/model/tools/btdterrain.hpp` (plus `btdfile.hpp` JSON editor model for Morrowind) | `engine/io/BtdReader.{hpp,cpp}` | Optional **`heightMapLOD4` / `landTexturesLOD4`** exposure for distant planet horizons; smooth per-pixel alpha splat blending (post-M69 debt) | File-backed lazy `LoadCellRaw(x, y)` for any cell (not just cell 0), `LoadCellQuadrantLtex(x, y)`, `StarfieldCdb` PBR terrain wiring |
| **Archives (`BSA` / `BA2`)** | `libs/files/ba2/bsaarchive.hpp`, `ba2archive.hpp` + `src/model/tools/assetresolver.hpp` | `engine/io/BsaReader.{hpp,cpp}`, `Ba2Reader.{hpp,cpp}` | Verify editor `AssetResolver` can delegate directly to `BsaReader`/`Ba2Reader`; keep BA2 v2/v3 LZ4 support aligned | Zero-Qt lazy in-memory extraction; already handles Starfield BA2 `DX10` + `GNRL` + `BSA` v103/v104/v105 |
| **`NIF` / CE2 `.mesh` / Skinning** | `libs/files/nif/nifparser.hpp`, `nifblockfile.hpp`, `nifskinning.hpp` | `engine/io/NifReader.{hpp,cpp}`, `MeshReader.{hpp,cpp}` | Audit any remaining Oblivion/FO3/FNV block types and editor-only write helpers (`nifanimationwriter`); migrate editor read path to `engine/io/` | Neutralized CE2 `.mesh` vertex-color blend masks (`9d0232d`), real bone-weight skinning (`M65`), Starfield NPC `minY` grounding (`3b03f77`) |
| **`ESM` / `NAVM` / `PACK` / `SCEN` / `VMAD`** | `libs/files/esm/esmreader.hpp`, `esmfile.hpp`, `records.hpp` (`~180` record headers) | `engine/io/EsmReader.{hpp,cpp}` | **Lazy `SCEN` offset indexing** (restore sub-minute cold loads after M70's 7,613 eager `SCEN` parses); `VMAD` v6 `Struct`/`Var` (`propType` 6/7/17); non-ref `PACK` `PLDT` types; `worldspaceFormId` exterior `NAVM` filter | Zero-Qt streaming `LAND` + `NAVM` (`NVNM` v17) offset indexing, `LTEX` `BNAM`, `VMAD` v6 basic properties |
| **Animations** | `libs/files/nifanim/` + `facefx/` | `engine/io/HkxReader.{hpp,cpp}`, `StarfieldAnimReader.{hpp,cpp}` | FaceFX (`.fuz`/`.lip`) remains editor/audio-side; native `.af` keyframe curve decode beyond duration/rootDelta | Zero-Qt `.afx`/`.agx`/`.rig`/`.af` reader (`M66`) |

**M73/M77 complete** (read-only audit; zero behavior changes). Next: **M74 — Unify Materials & Texture Budget**.

### M77 Shared Parity Gate Results (`M73–M77` Complete)

| Scene | World / Type | Exit | `NAVM` (polys) | AI Moving | Textured Terrain | GPU Tex (evict) | `model_errors` | Lit Pixels | FPS | RAM |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | ---: | ---: |
| `CityNewAtlantisLodgeInt` | Jemison Interior | `0` | `3` (`286`) | `9/9` (`4.20m`) | n/a (`0`) | `1,466 MB` (`71`) | `0` | `856,968` | `37.9` | `3,761 MB` |
| `NewAtlantisSpaceport` | Jemison Exterior | `0` | **`236`** (`4,062`) | `7/7` (`3.07m`) | **`60`** | `853 MB` (`43`) | `0` | `921,596` | `253.8` | `1,726 MB` |
| `CityAkilaCityTheRock` | Akila Interior | `0` | `1` (`198`) | `20/20` (`3.21m`) | n/a (`0`) | `1,113 MB` (`65`) | `1` (`BullpupDummyReceiver.nif`) | `918,299` | `65.7` | `1,008 MB` |
| `CityAkilaSpaceport01` | Akila Exterior | `0` | **`225`** (`3,611`) | `7/7` (`3.11m`) | **`76`** | `869 MB` (`37`) | `0` | `921,590` | `59.2` | `2,136 MB` |

- Shared zero-Qt library `openck_io_core` (`MaterialReader` + `BtdReader`) compiled once and linked by `openck_files`, `openck_model`, and `openck_world`.
- `test_editor_engine_parity.exe` → **`PASS: all 110 checks passed`** (includes Starfield `MAT baseTint` + `BTDB v6` parity).
- `test_engine_m64_sf_parity.exe` → **`PASS: all 80 checks passed`**.
- `test_btdterrain.exe` → **`EXIT=0`** (`2 passed, 0 failed, 1 skipped`).
- `dumpbin.exe /dependents .\build\bin\RelWithDebInfo\openck_engine.exe` → **`QT_DEPS=0`**.
- Note: `GL_RENDERER` reported `NVIDIA GeForce RTX 4070/PCIe/SSE2` (Windows OpenGL `WGL` ignores per-app `UserGpuPreferences` and follows the primary desktop adapter); AMD RX 5700 XT cross-vendor validation remains open.

---

## 11. Starfield Visual Polish, Streaming & Authentic Motion (`M78–M83`)

| Milestone | Theme | Scope & Done When |
| :--- | :--- | :--- |
| **M78** | **Distant `BTD` LOD Terrain & Starfield Fog Scaling** | Wire `BtdReader` (`LoadCellHeights` / `LoadLod4Maps`) into `LoadLodTerrainTile` so Starfield generates real distant LOD terrain beyond the `3×3` active window (`lod_terrain_tiles > 0`), and scale `env.fogEnd` for Starfield's `100m` cell scale instead of Morrowind's hardcoded `16–50m`. |
| **M79** | **Cold-Load Speed & Zero-Hitch Cell Streaming** | Reduce `Starfield.esm` cold-load times (currently ~2–3 min) via cached/indexed metadata and eliminate the mid-walk hang/stutter when streaming new exterior cells (background BA2/NIF/texture loading, incremental Jolt/navmesh rebuilds, and frame-budgeted GPU texture uploads). |
| **M80** | **Transform, Collision Seam, Decal & Terrain Splat Parity** | Validate the `268a149` 1:1 metre `BSGeometry::localTranslation` fix across interiors and exteriors, audit Starfield `REFR` Euler rotation signs/order, fix player fall-through at floor/platform/terrain seams (higher-resolution `BTD` terrain collision instead of `33×33`, accurate multi-part static-mesh collision + seam tolerance, and fall-below-world recovery), fix doubled/overlapping decal text (`"NATNATNA"`, `"NEW ATLANTIS TRANSIT"`) with proper alpha/depth-bias, and replace hard `32×32` quad terrain seams with smooth multi-layer alpha splat blending. |
| **M81** | **Missing Materials, Outfits & Eye Blending** | Fix remaining pitch-black walls (Lodge upper-right) and flat-white props/trim, add `StarfieldCdb` binary `baseTint` extraction + optional `Tools/ContentResources.zip` fallback, fix missing NPC outfit resolution (exterior NPCs in underwear), and add Starfield multi-layer eye iris blending. |
| **M82** | **`BSSkin::Instance` Inverse-Bind & Native `.af` Playback** | Parse `BSGeometry::skinRef` (`BSSkin::Instance` / `BSSkin::BoneData` inverse-bind matrices) in `NifReader.cpp` to retire the `-minY` lift hack (`3b03f77`), and decode `.af` v5 `rotA`/`rotB`/`posA`/`posB`/`scale` dequantization (building on `10b8791`'s verified framing) so NPCs walk, idle, and blend naturally instead of stiff A-pose procedural clips. |
| **M83** | **Cross-GPU & Multi-City Visual Gate** | Re-run visual PNG + `--ai-verify` checks across New Atlantis, Akila City, and at least one additional city/station (e.g. Cydonia or Neon), validate on **AMD Radeon RX 5700 XT** OpenGL driver (if primary display allows), keep `test_editor_engine_parity` + `test_engine_m64_sf_parity` green, and confirm `QT_DEPS=0`. |

---

## 12. Modern PBR Rendering, Post-Processing & CE2 Material Fidelity (`M84–M88`)

Goal: bring `openck_engine.exe` visually closer to retail Starfield (and benefit Skyrim/FO4/Oblivion/Morrowind with game-appropriate tuning) without breaking OpenGL 3.3 Core compatibility or zero-Qt status.

| Milestone | Theme | Scope & Done When |
| :--- | :--- | :--- |
| **M84** | **Cook-Torrance GGX PBR & Sky IBL Reflections** | Replace the Blinn-Phong specular lobe in `GlRenderer.cpp` with physically based **GGX normal distribution, Smith geometry shadowing, Schlick Fresnel**, energy-conserving diffuse/specular split, and a **procedural sky/hemisphere IBL reflection term** (driven by `uSkyZenith`, `uSkyHorizon`, `uGroundColor`, roughness, and metalness) so glass, brushed steel, painted hulls, and concrete catch realistic sky highlights. |
| **M85** | **HDR Tone Mapping (ACES), Bloom & Color Grading** | Upgrade the main lighting pass to an offscreen HDR framebuffer (`GL_RGBA16F`), add a multi-tap **bloom** extract/blur pass for emissive signs, lamps, and engines, and apply **ACES filmic tone mapping** with subtle exposure/contrast tuning and optional `--postprocess` toggle / quality guardrails. |
| **M86** | **Screen-Space Ambient Occlusion (SSAO)** | Add a lightweight **depth/normal-based SSAO pass** (with bilateral blur) into the post-process pipeline to ground props, deepen architectural corners, and eliminate the flat "floating" look on evenly lit interior and exterior surfaces. |
| **M87** | **Smooth `BTD` Terrain Splatting & `MATERIAL_LAYER` Blending** | Replace hard per-quad (`64×64`) `BTD` terrain texture transitions with **smooth multi-layer alpha-blended splatting** (using `ATXT`-style vertex-alpha overlays or a splat-weight texture in the terrain shader), and add initial **Starfield `MATERIAL_LAYER_0` / `MATERIAL_LAYER_1` blend mask support** so concrete, grime, and weathered trim regain micro-detail instead of flat single-layer color. |
| **M88** | **Expanded Lighting, Atmospheric Scattering & Visual Gate** | Raise the local point-light limit (or per-object light sorting/selection beyond 8 global lights), add soft **volumetric/height-based horizon haze & sun glow** tuned per Gamebryo generation, and verify New Atlantis, Lodge Interior, Akila City, and legacy titles with PNG captures, FPS checks, `test_editor_engine_parity`, `test_engine_m64_sf_parity`, and `QT_DEPS=0`. |

---

## 13. Pure Format Fidelity Across All 6 Game Eras (`M89–M99`)

**Source:** Full read-only multi-game audit (`openck_100pct_fidelity_audit.md`) at commit `8eb213a` (verified directly against source and retail Starfield binaries).  
**Rule:** Every milestone fixes real format decoding across the whole game (and legacy titles) — zero per-cell hacks, zero invented data, zero-Qt `openck_engine.exe` (`QT_DEPS=0`).

| Milestone | Theme | Audit Phase | Scope & Done When |
| :--- | :--- | :---: | :--- |
| **M89** | **Starfield Character Rig, `.af` Basis, `bsVersion 175` & Skinned PBR** | A | Fix `ParseSseSkeleton` `0.01f` metre scaling (eliminates Z-shaped abdomen — `1.7 cm` rig → `1.7 m` rig); apply `EngineQuatFromGame` to `.af` `dq` and **all** bone `dp` deltas (+ procedural fallbacks); accept Starfield `bsVersion 173..175` (`naked_m.nif`, `naked_f.nif`, chronowatch NIFs); offset or retire `-minY` lift hack; fix `StarfieldAnimReader` negative-shift UB, restore `sumSq` guard, and verify bit-7 / `1/32768` vs `sqrt(2)/32768` on high-angle clips; pass full PBR maps (`normal`/`rough`/`metal`/`ao`/`emissive`/`opacity`) through `SkinnedMeshRange`/`CreateSkinnedModelMesh`; fix `ApplyTalkingPose` head axis; add synthetic round-trip unit tests. |
| **M90** | **Cross-Game Surgical Bug Sweep** | A | Fix `BSTriShape` signed `int8_t/127` packed-normal bug in **both** `engine/io/NifReader.cpp` and `libs/files/nif/nifparser.cpp`; fix `ClassifyTes4Format` misclassifying **Skyrim LE** (`Skyrim.esm`) as `Fallout3`; fix `EngineQuatFromGameEuler` (`GameWorld.cpp:79-91`) applying TES3 sign-negation unconditionally to TES4/FO3/FNV/Skyrim/FO4/SF; wire `AudioEngine::SetListenerOrientation()`; fix `BhkToJolt` `bigTriangle` `14 B` vs `12 B` bounds check; stop `MeshReader` zeroing `weightsPerVertex` on tangent mismatch; default legacy `alphaTest = false` (parse `NiAlphaProperty`); apply `SSAO` to ambient only; add alpha-test cutout to `kShadowFragmentShader`; fix `PhysicsWorld` swimming buoyancy (`world.waterLevel`), uncapped accumulator, and `SetBodyEnabled` clobbering ragdoll layer; fix `GameWorld::SpawnDroppedPickup` `pop_back()` & `Ragdoll.cpp` marker checks. |
| **M91** | **ESM, Localized Strings & Plugin Parity (`libs/files/` → `engine/io/`)** | B | Port `.STRINGS`/`.DLSTRINGS`/`.ILSTRINGS` loader; switch `INFO` to `NAM1`/`TRDT`/group type `7`; parse `ARMA` `BOD2`, `TXST` `TX01..07`, `LTEX` `HNAM`/`SNAM`/`GNAM`, `DOFT==0` → `SOFT`, `LVLO` (OB `8 B` / FO3 `12 B`), and TES3 `WHGT`/`AMBI`/`NPDT`/`masterNames`/`FRMR` fields/`IndexTes3Land` last-wins; fix `.esl` `0x200` (incl. `GameWorld.cpp:2456`) & Starfield `0x400`/`0xFD` medium masters, `LoadWithOverlay` FormID remapping, and full `ApplyOverlayImpl` merging; parse `WTHR`, `CLMT`, `IMGS`/`IMAD`, `LIGH` (`DATA`/`FNAM`), `CELL` `XCLL`/`LTMP`, and `WATR`. |
| **M92** | **NIF, CE2 `.mesh`, Materials, Archives & Textures** | B | Read all 4 `BSGeometry` mesh slots + `BSConnectPoint::Parents/Children` + `localScale` orthonormalization; parse full CE2 `.mesh` channels (UV2, BGRA vertex colors, tangents, LODs, exact EOF, `bsVersion = 173`) and verify 10-10-10-2 normal signedness (`MeshReader.cpp:118` vs `nifparser.cpp:2449`); parse FO4 `BSTriShape` inline weights/tangents & `BSSkin` `dataSize == 0`; upgrade `MaterialReader`/`StarfieldCdb` to follow `Parent`/`LayerID` graphs, blend masks, BGSM/BGEM trailing shader params & FO4 `_s.dds`, plus `BSEffect`/`BSWater`/`BSSky`/`BSTree`/`BSGrass` shader props; drive culling (`glDisable(GL_CULL_FACE)`) from `twoSided`/`NiStencilProperty` and wrap mode from clamp flags; expand DDS (`BC6H`, `BGRA8`, `DXT2/4`, `R8`/`R8G8`, cubemaps, arrays, 8/16/24-bit uncompressed), RLE TGA, BMP, `GL_SRGB8_ALPHA8`; fix `BsaReader` Xbox/hash-only flags, `originalSize`, length validation & OB/FO3/FNV/DLC/Update archive ordering; add `Ba2Reader` `0xBAADF00D`, persistent open handles, and INI archive order. |
| **M93** | **Full Character, Animation, FaceGen & Player Customization** | B | Decode Starfield `.af` `scale`, `preBlockSize` curves, multi-block (`sectionCount > 2`), `flags & 4`, and wire `.afx`/`.agx` state graphs + `15` `driverBone` twist bones; raise bone cap `128 → 256`; verify HKX `0.01f` vs `kNifHavokToMeters` translation scale (`CharacterAssembly.cpp:1704`); fix Starfield `"WeaponLeft"`/`"R_Wrist"`/`"L_Wrist"` attachment bones, shield `isStarfield`, and non-fatal missing `HDPT`; preserve MW `soundgen:` keys, `MergePartModel` `alphaTest`/`normalTexture`, and left-limb winding; add OB/FO3/FNV `.kf` parser & TES3 `interp == 4` Euler keys; upgrade `HkxReader` (`TAG0` `PTCH`, interleaved/quantized, float/root-motion tracks); stop hardcoding `skyrim.esm` FaceGen paths; wire `.tri`/`.lip`/Starfield `FaceAnimation*.ba2` morphs & phoneme sync; render `0x00000007` player avatar with 1st/3rd-person toggle and full character customization UI (presets, sculpt, hair, eyes, sliders). |
| **M94** | **Native Havok Physics Parity (Retire Shortcuts)** | C | Add `bhkPackedNiTriStripsShape`, `bhkNiTriStripsShape`, `bhkListShape`, `bhkTransformShape`, `bhkSimpleShapePhantom`, and Havok constraints (`Ragdoll`/`Hinge`/`Prismatic`); support FO4 `bsVersion 130` rigid bodies; decode real Starfield `hknp` compound/tri-mesh shapes (retiring the `8eb213a` visual-mesh bypass once parity is proven); wire `mass`/`gravityFactor`, dynamic clutter, `RGDL` ragdolls, and Morrowind `RootCollisionNode`. |
| **M95** | **Data-Driven Weather, Per-Game Shaders, Terrain & LOD** | C | Replace the single hardcoded PBR+ACES+Mie-fog path with per-game-era lighting & fog pipelines driven by `WTHR`/`CLMT`/`IMGS`/`LIGH`/`XCLL`/`LTMP`/`WATR`/`WHGT`; support embedded NIF `NiPointLight` + dynamic torch/spell lights; add cubemaps/reflection probes, alpha-sorted transparency/OIT, projected decals, `GRAS`/foliage/wind, real water (reflection/refraction/depth/shoreline/flow/underwater), roof-occluded weather particles, textured/`NiParticleSystem` VFX, multi-level bloom, normal-aware SSAO, TAA/FXAA, point/spot shadows, dual TES moons/Starfield planets, volumetric god rays, skin SSS/hair/eye shading, skinned-draw frustum culling, and GPU instancing/batching; fix 16× legacy terrain UV stretching & `ATXT` sorting; stream Starfield BTD-only cells, `128×128` active terrain, and object/tree LOD (`.bto`/`.btr`/`.lod`). |
| **M96** | **Audio, Acoustic Spaces, Dialogue & Game-Faithful UI** | D | Add cross-platform `.xwm` + Starfield `.wem` (Wwise) decoding, `.lip` phoneme parser, OpenAL distance/rolloff/pitch/Doppler, `SOUN`/`SNDR`/`MUSC`/`MUST`/`REVB`/`ASPC`, EFX reverb/occlusion, BSA/BA2 voice/music lookup, music track rotation, 8/24-bit/float/ADPCM WAV, surface footsteps, and physics impact SFX; fix `DialogueSystem.cpp` hardcoded `0`s (`FacReactionLowest`/`Highest`, `RankRequirement`, `CreatureTarget`); replace raw Dear ImGui debug panels with clean game-faithful HUD/menu shells. |
| **M97** | **AI, Native `NAVM`, `PACK` & Perception** | D | Traverse native `NAVM` directly across TES4/FO3/FNV/Skyrim/FO4/SF (stop re-voxeling via Recast); fix `NavMesh.cpp:195` `fabs(ny)` ceilings & `cs` auto-inflation to `4.0m`; add dynamic door carving & off-mesh teleport/ladder links; wire `PGRD` graphs; execute full `PACK` `PKDT`/procedures/linked patrols/furniture/sit/sleep/eat/work/dialogue/escort/arrest schedules; add FOV/light/sound perception and richer `NpcAgent` combat tactics. |
| **M98** | **Scripting, Quests & Real `SCEN` Playback** | D | Support Starfield Papyrus v6+, missing 9 `PexVm` opcodes (`IS`, `STRUCT_*`, `ARRAY_*STRUCT`, `*GUARDS`), cross-script/parent calls, custom getters/setters, case-insensitive string compare, multi-object instances, latent calls/timers, and `VMAD` v6 structs/arrays; port `obscriptvm` for OB/FO3/FNV; expand `CTDA` conditions beyond 14 functions; implement `QUST` aliases/objectives/Story Manager/stage bitmasks; replace stub `SCEN` actions with real playback (cameras, voice, anim, emotions, headtrack). |
| **M99** | **Multithreaded Streaming, Cache Fixes & All-Game Gate** | D | Add worker-thread pool for zero-hitch BA2/BSA/NIF/DDS decompression & parsing, incremental multi-tile navmesh builds, and frame-budgeted GPU uploads; fix silent `maxTextureDim = 1024` CPU downsampling, bound missing-key `0` entries in `textureCache`, skip redundant `characterBaseSkinned` copies in `rebuildMeshes`, make Skyrim/FO4 `SCEN` indexing lazy, keep ESM handles open across `LoadScene`/`LoadCellNavMeshes`, and eliminate sync `Sound/Vo/` directory scans; add live smoke/character/dialogue/script tests across **MW, OB, FO3/FNV, Skyrim LE/SE, FO4, and SF** with `QT_DEPS=0`. |

---
