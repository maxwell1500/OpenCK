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

### Compatibility validation debt (synthetic only)
These titles are verified with **byte-exact synthetic fixtures only** (M37, M38, M39, M47, M48). There has been **no live validation against a real install**, and release notes state this.

| Title | Verified with | Still needed |
| :--- | :--- | :--- |
| Oblivion (`TES4`) | Synthetic BSA v103, NIF 20.0.0.5/bs11, 20-byte ESM header, 33x33 LAND | Live cell load, screenshots, stress cells, `model_errors=0`, leak check |
| Fallout 3 | Synthetic 24-byte ESM, BSA v104, NIF bs34 | Same |
| Fallout: New Vegas | Synthetic (shares the FO3 path) | Same, plus FNV-specific records |
| Skyrim LE | Synthetic (shares the SSE path, BSA v104) | Same, plus LE vs SE differences |
| Fallout 4 | Synthetic BA2 v1 (GNRL/DX10), NIF bs130, PEX 3.9; skinned meshes via `BSSkin::Instance` | Live cell load, hknp collision, previs/precombines, skinned NPCs |
| Starfield | Live `CreationKit - Shaders.ba2` (v2) only; synthetic v3/LZ4, `.mesh`, `BtdReader` | Real `Starfield.esm`, `BSGeometry -> .mesh` in a full cell load, planet terrain (`.btd`), `hknp` physics |

**Plan:** as installs become available, run the M40-style stress-cell suite (`model_errors=0`, `leaked=0`, 0% magenta screenshots, travel benchmark) per title and record the results in this file. Until a title has a live pass, keep its status as **Synthetic verified** in section 2 and in the release notes.

---
