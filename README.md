# OpenCK v4.0

**OpenCK** is a free, open-source Creation Kit alternative **and** standalone Gamebryo/Creation-Engine game builder for Windows.

It combines two tightly linked tools in one portable package:
1. **Creation Kit Editor (`openck.exe`, Qt 6)** — Edit `.esp` / `.esm` / `.esl` plugins, sculpt & procedurally generate multi-cell worlds, migrate TES3 plugins to TES5, edit `.nif` assets in **bundled Blender 4.2.5 LTS + NifTools**, and press **`F5` (Play-in-Editor)** to jump straight into a live scene in seconds.
2. **Zero-Qt Standalone Runtime (`openck_engine.exe`, C++17)** — Clean-room game engine with **0 Qt dependencies** (`Jolt Physics`, `SDL2`, `OpenGL 3.3`, `Dear ImGui`, `Recast/Detour`, `Lua 5.4.8`, `Papyrus PEX 3.2/3.9 VM`, clean-room `HkxReader`, dynamic `OpenAL`, `bcdec` BC1–BC7 + BC5 normal maps). Powers both Play-in-Editor (`F5`) and one-click standalone `.exe` exports for your own RPG or Shooter games.

**[Download the latest portable Windows release](https://github.com/maxwell1500/OpenCK/releases/latest)** (includes `openck.exe`, zero-Qt `openck_engine.exe`, and patched **Blender 4.2.5 LTS + `io_scene_niftools`**).

## Quick Start

- **Build**: [docs/BUILD.md](docs/BUILD.md)
- **Usage**: [docs/USER_GUIDE.md](docs/USER_GUIDE.md)
- **Architecture**: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)
- **v4.0 Unified Roadmap**: [ROADMAP_V4.md](ROADMAP_V4.md)
- **Third-Party Licenses**: [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md)
- **Changelog**: [CHANGELOG.md](CHANGELOG.md)

## Supported Game Formats

| Game / Format | Status | Notes |
| :--- | :--- | :--- |
| **Standalone Creator Games (TES3 / TES5)** | **Verified end-to-end** | Fantasy RPG & Sci-Fi Shooter starter shells, procedural landscapes, zero-Qt `.exe` export, zero retail assets required. |
| **Morrowind (`TES3`)** | **Live verified** | Exterior/interior streaming, `LAND`/`LTEX`/`VTEX`, `BODY`/`ARMO`/`CLOT`, `.kf`, `DIAL`/`INFO`/`SCVR`, `MWScript`, `REGN` weather, audio. |
| **Skyrim SE (`TES5`)** | **Live verified** | Zlib ESM streaming, lazy LZ4 BSAs, `bsVersion 100` `BSTriShape`, 33×33 `LAND`, FaceGen/hair tint, GPU BC1–BC7 + BC5 normal maps, HKX animation + 99-bone Jolt ragdolls, `PACK`/`XESP` AI, Papyrus PEX 3.2 VM. |
| **Oblivion (`TES4`), FO3, FNV, Skyrim LE** | **Format verified (synthetic)** | `BSA v103`, `NIF 20.0.0.5/bs11` & `20.2.0.7/bs34/bs83`, 20B/24B ESM headers; real retail installs were not present on the release machine. |
| **Fallout 4 (`FO4`)** | **Format verified (synthetic)** | Lazy `BA2 v1` (`GNRL`/`DX10`), `NIF bsVersion 130`, `PEX 3.9` structs. |
| **Starfield (`SF`)** | **Partial live + synthetic** | Live `BA2 v2` extraction (`CreationKit - Shaders.ba2`), synthetic `v3` raw LZ4, CE2 `.mesh` reader & `hknp` collision translation. |

*Retail plugins remain protected by the zero-Qt `OwnershipGuard` — retail masters require a licensed local install and cannot be redistributed in standalone exports.*

## Key Features

### World Building & Creator Loop
- **3-Button Welcome Hub:** *Open Mod / Plugin*, *New Standalone Game*, and *Migrate TES3 → TES5* + Recent Projects list.
- **Procedural Landscape Generator (`World → Generate Procedural Landscape…`):** 4 biome presets (*Temperate Valley*, *Alpine Peaks*, *Desert / Ashland*, *Coastal Island*), seeded fBm + ridged noise, hydraulic-lite & thermal erosion, river/coast carving, biome `VCLR` vertex colors, slope/elevation textures, auto-POIs + flattened roads, filtered prop scattering, instant NavMesh bake, and atomic undo/redo on both TES5 (`33×33`) and TES3 (`65×65`).
- **Clean RPG & Shooter Starter Shells:** Ready-to-play Fantasy RPG (*Sunforge Vale*) and Sci-Fi Shooter (*Orbital Rim*) templates with procedural outdoor landscapes, clean procedural `.nif` asset packs, quests, dialogue, weapons, and polished gold-RPG / cyan-Shooter engine HUDs.
- **Play-in-Editor (`F5`) & PIE Console:** One-key live testing in `openck_engine.exe` with camera-return on graceful exit, live stdout/stderr console dock, and live view-distance / LOD / fog sliders.
- **Standalone Game Exporter:** One-click zero-Qt `.exe` export audited to contain zero Qt DLLs and zero retail assets.

### Modding, Migration & Asset Tooling
- **TES3 → TES5 Migration Wizard (`Tools → Migrate TES3 to TES5…`):** Splits `65×65` TES3 terrain into `2×2` TES5 `33×33` cells, migrates objects, `XTEL` doors, `PACK`/`PKID` AI, `QUST`/`DIAL`/`INFO`/`CTDA`, `MWScript → .psc`, and static NetImmerse `4.0.0.2` NIFs to `20.2.0.7`.
- **Bundled Patched Blender 4.2.5 LTS + NifTools:** Pre-configured for one-click NIF round-trip editing.
- **Full Creation Kit Suite:** Object Window, Cell View, Render Window with gizmos, Landscape Sculpting + PNG/RAW16 heightmap import, Road Painter, Foliage Scatter, Bi-Directional Door Linker, NavMesh overlay, Archive Browser (`BSA`/`BA2`), Papyrus/ObScript editors, and ESL FormID compactor.

## Build & Test

```powershell
cmake -S openck -B build -G "Visual Studio 17 2022" -A x64 -DOPENCK_BUNDLE_BLENDER=ON
cmake --build build --config RelWithDebInfo --target openck openck_engine all_tests -- /m
ctest --test-dir build -C RelWithDebInfo --output-on-failure
```

## License

GNU General Public License v3.0 — See [LICENSE](LICENSE) and [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md) for full details.
