# OpenCK v3.0 clean-room non-Qt engine runtime (zero Qt6 dependencies).
include(FetchContent)

# Jolt Physics v5.2.0 (MIT)
set(DOUBLE_PRECISION OFF CACHE BOOL "" FORCE)
set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)
set(USE_SSE4_2 ON CACHE BOOL "" FORCE)
set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "" FORCE)
set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)
FetchContent_Declare(joltphysics
    GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
    GIT_TAG v5.2.0
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR Build
)
FetchContent_MakeAvailable(joltphysics)

# SDL2 release-2.30.11 (zlib), static lib linked into the executable.
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
FetchContent_Declare(sdl2
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG release-2.30.11
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(sdl2)

# Dear ImGui v1.91.5 (MIT), no CMakeLists: sources compile straight into openck_engine.
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.91.5
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(imgui)

# Lua 5.4.8 (MIT) - real gameplay scripting VM. The repository ships no CMakeLists;
# onelua.c builds the full core+standard libraries as one static object with MAKE_LIB.
FetchContent_Declare(lua
    GIT_REPOSITORY https://github.com/lua/lua.git
    GIT_TAG v5.4.8
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(lua)

# zlib 1.3.1 is declared in top-level CMakeLists.txt so openck_io_core and
# engine/ share a single target without Qt dependencies.
# LZ4 1.10.0 (BSD-2-Clause).
FetchContent_Declare(lz4
    GIT_REPOSITORY https://github.com/lz4/lz4.git
    GIT_TAG v1.10.0
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(lz4)
set(openck_lz4_sources
    ${lz4_SOURCE_DIR}/lib/lz4.c
    ${lz4_SOURCE_DIR}/lib/lz4hc.c
    ${lz4_SOURCE_DIR}/lib/lz4frame.c
    ${lz4_SOURCE_DIR}/lib/xxhash.c
)
add_library(openck_lz4 STATIC ${openck_lz4_sources})
target_include_directories(openck_lz4 PUBLIC ${lz4_SOURCE_DIR}/lib)
if(MSVC)
    set_source_files_properties(${openck_lz4_sources} PROPERTIES COMPILE_OPTIONS "/w")
else()
    set_source_files_properties(${openck_lz4_sources} PROPERTIES COMPILE_OPTIONS "-w")
endif()
if(MSVC)
    add_library(openck_lua STATIC ${lua_SOURCE_DIR}/onelua.c)
    target_compile_options(openck_lua PRIVATE /w)
else()
    add_library(openck_lua STATIC ${lua_SOURCE_DIR}/onelua.c)
    target_compile_options(openck_lua PRIVATE -w)
endif()
target_include_directories(openck_lua PUBLIC ${lua_SOURCE_DIR})
target_compile_definitions(openck_lua PRIVATE MAKE_LIB)

# Recast & Detour v1.6.0 (zlib) - real navmesh generation and pathfinding.
# CMake 4 needs an explicit policy floor for recastnavigation's cmake_minimum_required(3.1).
set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "Allow subprojects with older CMake minimums" FORCE)
set(RECASTNAVIGATION_DEMO OFF CACHE BOOL "" FORCE)
set(RECASTNAVIGATION_TESTS OFF CACHE BOOL "" FORCE)
set(RECASTNAVIGATION_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(recastnavigation
    GIT_REPOSITORY https://github.com/recastnavigation/recastnavigation.git
    GIT_TAG v1.6.0
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(recastnavigation)
foreach(_recast_target Recast Detour DetourCrowd DetourTileCache DebugUtils)
    if(TARGET ${_recast_target})
        target_compile_options(${_recast_target} PRIVATE
            $<$<CXX_COMPILER_ID:MSVC>:/w>
            $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w>
        )
    endif()
endforeach()

find_package(OpenGL REQUIRED)

add_library(openck_physics STATIC physics/PhysicsWorld.cpp physics/BhkToJolt.cpp)
target_include_directories(openck_physics PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/physics)
target_compile_definitions(openck_physics PRIVATE NOMINMAX)
target_link_libraries(openck_physics PUBLIC Jolt)

# Pure C++17 (zero Qt/SDL/OpenGL) skeleton FK, animation state machine and Jolt ragdoll.
add_library(openck_anim STATIC
    anim/Skeleton.cpp
    anim/AnimStateMachine.cpp
    physics/Ragdoll.cpp
)
target_include_directories(openck_anim PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(openck_anim PRIVATE NOMINMAX)
target_link_libraries(openck_anim PUBLIC openck_physics)

# Pure C++17 (zero Qt/SDL/OpenGL) Recast+Detour navmesh + NPC agent.
add_library(openck_ai STATIC
    ai/NavMesh.cpp
    ai/NpcAgent.cpp
)
target_include_directories(openck_ai PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(openck_ai PRIVATE NOMINMAX)
target_link_libraries(openck_ai PUBLIC openck_physics Recast Detour)

# Pure C++17 (zero Qt) audio: dynamic OpenAL 1.1 loader + WAV/OGG Vorbis decoders.
if(MSVC)
    set_source_files_properties(../external/stb_vorbis.c PROPERTIES COMPILE_OPTIONS "/w")
else()
    set_source_files_properties(../external/stb_vorbis.c PROPERTIES COMPILE_OPTIONS "-w")
endif()
add_library(openck_audio STATIC
    audio/AudioEngine.cpp
    audio/FuzXwmDecoder.cpp
    ../external/stb_vorbis.c
)
target_include_directories(openck_audio PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(openck_audio PRIVATE NOMINMAX STB_VORBIS_NO_PUSHDATA_API STB_VORBIS_NO_STDIO)
target_link_libraries(openck_audio PUBLIC openck_physics)
if(NOT WIN32)
    target_link_libraries(openck_audio PUBLIC ${CMAKE_DL_LIBS})
endif()

# Pure C++17 (zero Qt) gameplay session: stats, inventory, quests, combat, doors, atomic saves.
add_library(openck_game STATIC game/GameSession.cpp game/DialogueSystem.cpp game/RpgSystem.cpp game/EconomySystem.cpp game/StarMap.cpp script/PexVm.cpp)
target_include_directories(openck_game PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(openck_game PRIVATE NOMINMAX)
if(MSVC)
    target_compile_options(openck_game PRIVATE /bigobj)
endif()
target_link_libraries(openck_game PUBLIC openck_world openck_ai openck_physics)

# Pure C++17 (zero Qt) sandboxed Lua 5.4 host wired to GameSession.
add_library(openck_script STATIC script/LuaHost.cpp)
target_include_directories(openck_script PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(openck_script PRIVATE NOMINMAX)
target_link_libraries(openck_script PUBLIC openck_lua openck_game)

# Pure C++17 (zero Qt) retail ownership guard library (openck_security) is
# defined in the top-level CMakeLists so the editor and engine share one core.

add_executable(openck_engine
    src/main.cpp
    src/CrashHandler.cpp
    render/GlRenderer.cpp
    render/StarMapView.cpp
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl2.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(openck_engine PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)
target_compile_definitions(openck_engine PRIVATE SDL_MAIN_HANDLED NOMINMAX OPENCK_VERSION="${PROJECT_VERSION}")

# Pure C++17 (zero Qt/SDL/OpenGL) ESM/NIF loaders + game.json world + Jolt setup.
add_library(openck_world STATIC
    io/BethReflection.cpp
    io/SptReader.cpp
    io/NifReader.cpp
    io/StarfieldAnimReader.cpp
    io/EsmReader.cpp
    io/BsaReader.cpp
    io/Ba2Reader.cpp
    io/MeshReader.cpp
    io/HkxReader.cpp
    io/GameManifest.cpp
    script/MwScript.cpp
    script/ObScriptVm.cpp
    render/ImageLoader.cpp
    render/GameWorld.cpp
    render/CharacterAssembly.cpp
    game/SpaceshipSystem.cpp
)
target_include_directories(openck_world PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(openck_world PRIVATE NOMINMAX)
target_link_libraries(openck_world PUBLIC openck_io_core openck_physics openck_anim zlibstatic openck_lz4)

target_link_libraries(openck_engine PRIVATE openck_world openck_anim openck_ai openck_audio openck_game openck_script openck_physics openck_security SDL2::SDL2-static OpenGL::GL)
if(WIN32)
    target_link_libraries(openck_engine PRIVATE psapi)
endif()

install(TARGETS openck_engine RUNTIME DESTINATION bin)

add_executable(test_engine_m0 tests/test_engine_m0.cpp)
target_compile_definitions(test_engine_m0 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m0 PRIVATE Jolt)

add_executable(test_physics_jolt tests/test_physics_jolt.cpp)
target_compile_definitions(test_physics_jolt PRIVATE NOMINMAX)
target_link_libraries(test_physics_jolt PRIVATE openck_physics)

add_executable(test_bhk_to_jolt tests/test_bhk_to_jolt.cpp)
target_compile_definitions(test_bhk_to_jolt PRIVATE NOMINMAX)
target_link_libraries(test_bhk_to_jolt PRIVATE openck_physics)

add_executable(test_engine_m3 tests/test_engine_m3.cpp)
target_compile_definitions(test_engine_m3 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m3 PRIVATE openck_world openck_physics)

add_executable(test_engine_m4 tests/test_engine_m4.cpp)
target_compile_definitions(test_engine_m4 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m4 PRIVATE openck_anim openck_physics)

add_executable(test_engine_m5 tests/test_engine_m5.cpp)
target_compile_definitions(test_engine_m5 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m5 PRIVATE openck_ai openck_audio openck_physics)

add_executable(test_engine_m6 tests/test_engine_m6.cpp)
target_compile_definitions(test_engine_m6 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m6 PRIVATE openck_script openck_game openck_world openck_ai openck_physics)

add_executable(test_engine_m8 tests/test_engine_m8.cpp)
target_compile_definitions(test_engine_m8 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m8 PRIVATE openck_world openck_physics openck_security)

add_executable(test_engine_m9 tests/test_engine_m9.cpp)
target_compile_definitions(test_engine_m9 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m9 PRIVATE openck_game openck_world openck_physics openck_security)

add_executable(test_engine_m10 tests/test_engine_m10.cpp)
target_compile_definitions(test_engine_m10 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m10 PRIVATE openck_game openck_world openck_physics openck_security)
if(WIN32)
    target_link_libraries(test_engine_m10 PRIVATE psapi)
endif()

add_executable(test_engine_m11 tests/test_engine_m11.cpp)
target_compile_definitions(test_engine_m11 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m11 PRIVATE openck_game openck_world openck_physics openck_security)
if(WIN32)
    target_link_libraries(test_engine_m11 PRIVATE psapi)
endif()

add_executable(test_engine_m12 tests/test_engine_m12.cpp)
target_compile_definitions(test_engine_m12 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m12 PRIVATE openck_game openck_world openck_anim openck_physics openck_security)
if(WIN32)
    target_link_libraries(test_engine_m12 PRIVATE psapi)
endif()

add_executable(test_engine_m13 tests/test_engine_m13.cpp)
target_compile_definitions(test_engine_m13 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m13 PRIVATE openck_game openck_world openck_anim openck_physics openck_security)
if(WIN32)
    target_link_libraries(test_engine_m13 PRIVATE psapi)
endif()

add_executable(test_engine_m14 tests/test_engine_m14.cpp)
target_compile_definitions(test_engine_m14 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m14 PRIVATE openck_game openck_world openck_anim openck_physics openck_security)
if(WIN32)
    target_link_libraries(test_engine_m14 PRIVATE psapi)
endif()

add_executable(test_engine_m15 tests/test_engine_m15.cpp)
target_compile_definitions(test_engine_m15 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m15 PRIVATE openck_game openck_world openck_anim openck_physics openck_security)
if(WIN32)
    target_link_libraries(test_engine_m15 PRIVATE psapi)
endif()

add_executable(test_engine_m16 tests/test_engine_m16.cpp)
target_compile_definitions(test_engine_m16 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m16 PRIVATE openck_game openck_world openck_anim openck_audio openck_physics openck_security)
if(WIN32)
    target_link_libraries(test_engine_m16 PRIVATE psapi)
endif()

add_executable(test_engine_m17 tests/test_engine_m17.cpp)
target_compile_definitions(test_engine_m17 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m17 PRIVATE openck_world)

add_executable(test_engine_m18 tests/test_engine_m18.cpp)
target_compile_definitions(test_engine_m18 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m18 PRIVATE openck_world openck_physics)
if(WIN32)
    target_link_libraries(test_engine_m18 PRIVATE psapi)
endif()

add_executable(test_engine_m19 tests/test_engine_m19.cpp)
target_compile_definitions(test_engine_m19 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m19 PRIVATE openck_game openck_world openck_physics)
if(WIN32)
    target_link_libraries(test_engine_m19 PRIVATE psapi)
endif()

add_executable(test_engine_m20 tests/test_engine_m20.cpp)
target_compile_definitions(test_engine_m20 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m20 PRIVATE openck_game openck_world openck_physics)
if(WIN32)
    target_link_libraries(test_engine_m20 PRIVATE psapi)
endif()

add_executable(test_engine_m21 tests/test_engine_m21.cpp)
target_compile_definitions(test_engine_m21 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m21 PRIVATE openck_game openck_world openck_physics)
if(WIN32)
    target_link_libraries(test_engine_m21 PRIVATE psapi)
endif()

add_executable(test_engine_m22 tests/test_engine_m22.cpp)
target_compile_definitions(test_engine_m22 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m22 PRIVATE openck_world openck_physics)
if(WIN32)
    target_link_libraries(test_engine_m22 PRIVATE psapi)
endif()

add_executable(test_engine_m24 tests/test_engine_m24.cpp)
target_compile_definitions(test_engine_m24 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m24 PRIVATE openck_game openck_world openck_anim openck_physics openck_security)
if(WIN32)
    target_link_libraries(test_engine_m24 PRIVATE psapi)
endif()

add_executable(test_engine_m27 tests/test_engine_m27.cpp)
target_compile_definitions(test_engine_m27 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m27 PRIVATE openck_world openck_physics openck_security zlibstatic)
if(WIN32)
    target_link_libraries(test_engine_m27 PRIVATE psapi)
endif()

add_executable(test_engine_m29 tests/test_engine_m29.cpp)
target_compile_definitions(test_engine_m29 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m29 PRIVATE openck_world openck_anim openck_physics)
if(WIN32)
    target_link_libraries(test_engine_m29 PRIVATE psapi)
endif()

add_executable(test_engine_m30 tests/test_engine_m30.cpp)
target_compile_definitions(test_engine_m30 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m30 PRIVATE openck_world openck_physics)
if(WIN32)
    target_link_libraries(test_engine_m30 PRIVATE psapi)
endif()

add_executable(test_engine_m34 tests/test_engine_m34.cpp)
target_compile_definitions(test_engine_m34 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m34 PRIVATE openck_game openck_world openck_physics openck_security)
if(WIN32)
    target_link_libraries(test_engine_m34 PRIVATE psapi)
endif()

add_executable(test_engine_m37 tests/test_engine_m37.cpp)
target_compile_definitions(test_engine_m37 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m37 PRIVATE openck_world openck_physics openck_security zlibstatic)
if(WIN32)
    target_link_libraries(test_engine_m37 PRIVATE psapi)
endif()

add_executable(test_engine_m38 tests/test_engine_m38.cpp)
target_compile_definitions(test_engine_m38 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m38 PRIVATE openck_game openck_world openck_physics openck_security zlibstatic)
if(WIN32)
    target_link_libraries(test_engine_m38 PRIVATE psapi)
endif()

add_executable(test_engine_m39 tests/test_engine_m39.cpp)
target_compile_definitions(test_engine_m39 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m39 PRIVATE openck_world openck_physics openck_security zlibstatic openck_lz4)
if(WIN32)
    target_link_libraries(test_engine_m39 PRIVATE psapi)
endif()

add_executable(test_engine_m40 tests/test_engine_m40.cpp)
target_compile_definitions(test_engine_m40 PRIVATE NOMINMAX)
target_link_libraries(test_engine_m40 PRIVATE openck_game openck_world openck_anim openck_physics openck_security)
if(WIN32)
    target_link_libraries(test_engine_m40 PRIVATE psapi)
endif()

add_executable(test_engine_m45_render tests/test_engine_m45_render.cpp render/GlRenderer.cpp)
target_include_directories(test_engine_m45_render PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(test_engine_m45_render PRIVATE SDL_MAIN_HANDLED NOMINMAX)
target_link_libraries(test_engine_m45_render PRIVATE openck_game openck_world openck_anim openck_physics openck_security SDL2::SDL2-static OpenGL::GL)
if(WIN32)
    target_link_libraries(test_engine_m45_render PRIVATE psapi)
endif()

add_executable(test_engine_m46_audio tests/test_engine_m46_audio.cpp)
target_compile_definitions(test_engine_m46_audio PRIVATE NOMINMAX)
target_link_libraries(test_engine_m46_audio PRIVATE openck_audio openck_world openck_physics)
if(WIN32)
    target_link_libraries(test_engine_m46_audio PRIVATE psapi)
endif()

add_executable(test_engine_m47_fo4_sf tests/test_engine_m47_fo4_sf.cpp)
target_compile_definitions(test_engine_m47_fo4_sf PRIVATE NOMINMAX)
target_link_libraries(test_engine_m47_fo4_sf PRIVATE openck_world openck_physics zlibstatic)
if(WIN32)
    target_link_libraries(test_engine_m47_fo4_sf PRIVATE psapi)
endif()

add_executable(test_engine_m48_hkx_nif tests/test_engine_m48_hkx_nif.cpp)
target_compile_definitions(test_engine_m48_hkx_nif PRIVATE NOMINMAX)
target_link_libraries(test_engine_m48_hkx_nif PRIVATE openck_world openck_physics)

add_executable(test_engine_m51_scene tests/test_engine_m51_scene.cpp)
target_include_directories(test_engine_m51_scene PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/io
    ${CMAKE_CURRENT_SOURCE_DIR}/game
    ${CMAKE_CURRENT_SOURCE_DIR}/render
    ${CMAKE_CURRENT_SOURCE_DIR}/physics)
target_compile_definitions(test_engine_m51_scene PRIVATE NOMINMAX)
target_link_libraries(test_engine_m51_scene PRIVATE openck_game openck_world openck_physics openck_audio openck_script openck_lua openck_anim openck_ai)

add_executable(test_engine_m54_pex_debug tests/test_engine_m54_pex_debug.cpp)
target_include_directories(test_engine_m54_pex_debug PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/script)
target_compile_definitions(test_engine_m54_pex_debug PRIVATE NOMINMAX)
target_link_libraries(test_engine_m54_pex_debug PRIVATE openck_game openck_world openck_physics openck_audio openck_script openck_lua openck_anim openck_ai)

add_executable(test_engine_m64_sf_parity tests/test_engine_m64_sf_parity.cpp)
target_compile_definitions(test_engine_m64_sf_parity PRIVATE NOMINMAX)
target_link_libraries(test_engine_m64_sf_parity PRIVATE openck_world openck_ai openck_physics zlibstatic)
if(WIN32)
    target_link_libraries(test_engine_m64_sf_parity PRIVATE psapi)
endif()

add_executable(test_engine_phase1 tests/test_engine_phase1.cpp)
target_compile_definitions(test_engine_phase1 PRIVATE NOMINMAX)
target_link_libraries(test_engine_phase1 PRIVATE openck_world openck_io_core openck_physics zlibstatic)

add_executable(test_engine_phase2_ships tests/test_engine_phase2_ships.cpp)
target_compile_definitions(test_engine_phase2_ships PRIVATE NOMINMAX)
target_link_libraries(test_engine_phase2_ships PRIVATE openck_game openck_world openck_io_core openck_physics zlibstatic)

add_executable(test_engine_phase5_starfield_esm tests/test_engine_phase5_starfield_esm.cpp)
target_compile_definitions(test_engine_phase5_starfield_esm PRIVATE NOMINMAX)
target_link_libraries(test_engine_phase5_starfield_esm PRIVATE openck_world openck_game zlibstatic)

add_executable(test_engine_phase6_obscript tests/test_engine_phase6_obscript.cpp)
target_compile_definitions(test_engine_phase6_obscript PRIVATE NOMINMAX)
target_link_libraries(test_engine_phase6_obscript PRIVATE openck_game openck_world openck_physics zlibstatic)
if(WIN32)
    target_link_libraries(test_engine_phase6_obscript PRIVATE psapi)
endif()

if(BUILD_TESTS)
    add_test(NAME test_engine_m0 COMMAND test_engine_m0)
    add_test(NAME test_physics_jolt COMMAND test_physics_jolt)
    add_test(NAME test_bhk_to_jolt COMMAND test_bhk_to_jolt)
    add_test(NAME test_engine_m3 COMMAND test_engine_m3)
    add_test(NAME test_engine_m4 COMMAND test_engine_m4)
    add_test(NAME test_engine_m5 COMMAND test_engine_m5)
    add_test(NAME test_engine_m6 COMMAND test_engine_m6)
    add_test(NAME test_engine_m8 COMMAND test_engine_m8)
    add_test(NAME test_engine_m9 COMMAND test_engine_m9)
    add_test(NAME test_engine_m10 COMMAND test_engine_m10)
    add_test(NAME test_engine_m11 COMMAND test_engine_m11)
    add_test(NAME test_engine_m12 COMMAND test_engine_m12)
    add_test(NAME test_engine_m13 COMMAND test_engine_m13)
    add_test(NAME test_engine_m14 COMMAND test_engine_m14)
    add_test(NAME test_engine_m15 COMMAND test_engine_m15)
    add_test(NAME test_engine_m16 COMMAND test_engine_m16)
    add_test(NAME test_engine_m17 COMMAND test_engine_m17)
    add_test(NAME test_engine_m18 COMMAND test_engine_m18)
    add_test(NAME test_engine_m19 COMMAND test_engine_m19)
    add_test(NAME test_engine_m20 COMMAND test_engine_m20)
    add_test(NAME test_engine_m21 COMMAND test_engine_m21)
    add_test(NAME test_engine_m22 COMMAND test_engine_m22)
    add_test(NAME test_engine_m24 COMMAND test_engine_m24)
    add_test(NAME test_engine_m27 COMMAND test_engine_m27)
    add_test(NAME test_engine_m29 COMMAND test_engine_m29)
    add_test(NAME test_engine_m30 COMMAND test_engine_m30)
    add_test(NAME test_engine_m34 COMMAND test_engine_m34)
    add_test(NAME test_engine_m37 COMMAND test_engine_m37)
    add_test(NAME test_engine_m38 COMMAND test_engine_m38)
    add_test(NAME test_engine_m39 COMMAND test_engine_m39)
    add_test(NAME test_engine_m40 COMMAND test_engine_m40)
    add_test(NAME test_engine_m45_render COMMAND test_engine_m45_render)
    add_test(NAME test_engine_m46_audio COMMAND test_engine_m46_audio)
    add_test(NAME test_engine_m47_fo4_sf COMMAND test_engine_m47_fo4_sf)
    add_test(NAME test_engine_m48_hkx_nif COMMAND test_engine_m48_hkx_nif)
    add_test(NAME test_engine_m51_scene COMMAND test_engine_m51_scene)
    add_test(NAME test_engine_m54_pex_debug COMMAND test_engine_m54_pex_debug)
    add_test(NAME test_engine_m64_sf_parity COMMAND test_engine_m64_sf_parity)
    add_test(NAME test_engine_phase1 COMMAND test_engine_phase1)
    add_test(NAME test_engine_phase2_ships COMMAND test_engine_phase2_ships)
    add_test(NAME test_engine_phase5_starfield_esm COMMAND test_engine_phase5_starfield_esm)
    add_test(NAME test_engine_phase6_obscript COMMAND test_engine_phase6_obscript)
endif()
