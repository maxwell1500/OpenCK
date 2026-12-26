# Third-Party Licenses & Attribution

OpenCK is licensed under the **GNU General Public License v3.0 (GPL-3.0)**.  
Below are the third-party libraries fetched or vendored by OpenCK (`openck/` and `openck/engine/`).

| Library | License | Role | Source / Notes |
| :--- | :--- | :--- | :--- |
| **Jolt Physics** (v5.2.0) | MIT | Clean-room rigid body, constraint, ragdoll & `CharacterVirtual` physics engine (Havok replacement) | `https://github.com/jrouwe/JoltPhysics` (FetchContent) |
| **SDL2** (2.30.11) | zlib | Zero-Qt windowing, OpenGL context & input backend for `openck_engine.exe` | `https://github.com/libsdl-org/SDL` (FetchContent, static) |
| **Dear ImGui** (v1.91.5) | MIT | In-game HUD, dialogue, inventory, journal & Pause/Settings UI for `openck_engine.exe` | `https://github.com/ocornut/imgui` (FetchContent) |
| **Lua** (5.4.8) | MIT | Sandboxed scripting VM (`LuaHost`) | `https://github.com/lua/lua` (FetchContent) |
| **Recast & Detour** (v1.6.0) | zlib | NavMesh baking, pathfinding & raycasting | `https://github.com/recastnavigation/recastnavigation` (FetchContent) |
| **zlib** (1.3.1) | zlib | TES4/TES5 ESM, BSA v103/v104 & BA2 decompression | FetchContent |
| **LZ4** (1.10.0) | BSD-2-Clause | Skyrim SE BSA v105 & Starfield BA2 v3 decompression | FetchContent (`openck_lz4`) |
| **bcdec** (v0.985) | MIT / Unlicense | BC7 DDS software fallback decoder (`engine/render/bcdec.h`) | Vendored single header, license header preserved |
| **minimp3** | CC0 / Public Domain | Morrowind MP3 music playback (`engine/audio/minimp3.h`) | Vendored single header |
| **stb_vorbis** | Public Domain / MIT | Ogg Vorbis audio decoder (`external/stb_vorbis.c`) | Vendored single source |
| **OpenAL** (runtime dynamic) | LGPL-2.1 (OpenAL Soft) | Positional 3D audio loaded dynamically (`soft_oal.dll` / `OpenAL32.dll`) | Runtime optional, not linked statically |
| **Qt 6** | LGPLv3 | Editor GUI (`openck.exe`) only — **never linked into `openck_engine.exe`** | `https://www.qt.io` |
| **Blender** (4.2.5, optional bundle) | GPL-3.0 | Bundled external 3D authoring tool for `openck.exe` | `https://www.blender.org` |

No proprietary game assets, executables, or Bethesda source code are bundled with OpenCK.
