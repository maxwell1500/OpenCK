cmake_minimum_required(VERSION 3.16)

project(openck_tests LANGUAGES CXX)

enable_testing()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Test Xml)

# qtadvanceddocking-qt6 builds to ${CMAKE_BINARY_DIR}/${ads_PlatformDir}/bin/<Config>,
# but openck.exe and the test exes all run from ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/<Config>.
# windeployqt doesn't know about ADS, so nothing ever deployed the DLL next to the
# binaries; openck_view-linked tests died with 0xc0000135 (STATUS_DLL_NOT_FOUND) on CI.
# Copy it next to openck.exe (same directory as the test exes) with every build.
add_custom_target(copy_ads_dll ALL DEPENDS qtadvanceddocking-qt6)
add_custom_command(TARGET copy_ads_dll POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:qtadvanceddocking-qt6>
        "$<TARGET_FILE_DIR:openck>/"
    COMMENT "Copying qtadvanceddocking-qt6.dll next to openck.exe"
)

# Stubs for view-layer symbols referenced by openck_model
add_library(test_stubs STATIC test_stubs.cpp)
target_link_libraries(test_stubs PRIVATE Qt6::Core)
target_include_directories(test_stubs PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
    ${CMAKE_CURRENT_SOURCE_DIR}/../libs/files
    ${CMAKE_CURRENT_SOURCE_DIR}/../libs/files/esm
)

# Common include dirs needed by all test targets
set(TEST_INCLUDE_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_SOURCE_DIR}/libs/files
    ${CMAKE_SOURCE_DIR}/libs/files/esm
    ${CMAKE_SOURCE_DIR}/libs/files/log
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/model/world
)

# Helper to register a test with the correct working directory on Windows.
# Every test gets OPENCK_LOG_DIR pointing at an out-of-tree folder so any
# openck_*.log written during the run (e.g. by the spawned openck.exe CLI in
# test_cli) never lands next to the test executables in build/bin.
function(openck_add_test name)
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
        WORKING_DIRECTORY "$<TARGET_FILE_DIR:${name}>"
        ENVIRONMENT "OPENCK_LOG_DIR=${CMAKE_BINARY_DIR}/test-logs"
    )
endfunction()

# Registers a test that reads a large amount of real game data.
#
# QTest kills a test function that runs longer than five minutes, reporting it
# as a fatal "timed out" failure with exit code 0xC0000409 - which is easy to
# misread as a crash or a stack corruption. The fidelity and loader tests walk
# or stream whole master files and have been observed between 108 s and 301 s
# purely on disk-cache warmth, so they land on either side of that boundary
# from run to run. Raise the per-function watchdog for these rather than let a
# cache-warm machine fail a correct run.
function(openck_add_heavy_test name)
    openck_add_test(${name})
    set_tests_properties(${name} PROPERTIES
        ENVIRONMENT "OPENCK_LOG_DIR=${CMAKE_BINARY_DIR}/test-logs;QTEST_FUNCTION_TIMEOUT=3600000"
        TIMEOUT 3900
    )
endfunction()

# ESM I/O round-trip tests
add_executable(test_pluginio test_pluginio.cpp)
target_link_libraries(test_pluginio PRIVATE openck_esm Qt6::Test)
target_include_directories(test_pluginio PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_pluginio)

# Integration tests (collection + JSON)
add_executable(test_integration test_integration.cpp)
target_link_libraries(test_integration PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_integration PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_integration)

# Loader: exercises the threaded Document/Data load path (DocumentMediator +
# Loader) against a plugin produced with the ESM writer. One signal per
# document, exactly once; no respawn of a finished preload.
add_executable(test_loader test_loader.cpp)
target_link_libraries(test_loader PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_loader PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_heavy_test(test_loader)

# Conflict detection tests
add_executable(test_conflict test_conflict.cpp)
target_link_libraries(test_conflict PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_conflict PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_conflict)

# Data model tests
add_executable(test_datamodel test_datamodel.cpp)
target_link_libraries(test_datamodel PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_datamodel PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_datamodel)

# Wiring regression tests (CkId disk aliases / component macro / save array)
add_executable(test_wiring test_wiring.cpp)
target_link_libraries(test_wiring PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_wiring PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_wiring)

# Search algorithm tests
add_executable(test_searchalgorithm test_searchalgorithm.cpp)
target_link_libraries(test_searchalgorithm PRIVATE Qt6::Test)
target_include_directories(test_searchalgorithm PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_searchalgorithm)

# Column validator tests
add_executable(test_columnvalidator test_columnvalidator.cpp)
target_link_libraries(test_columnvalidator PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_columnvalidator PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_columnvalidator)

# EditRecordCommand tests
# Record edit session: every record dialog edits a working copy, not the base record.
# Per-record custom data widgets: edits must reach the record via the session.
# FormID vector tables: cell edits must reach the component vector.
add_executable(test_formidvectortables test_formidvectortables.cpp
  ${CMAKE_SOURCE_DIR}/src/view/widgets/formcomponentwidget.cpp
  ${CMAKE_SOURCE_DIR}/src/view/widgets/formpickerwidget.cpp
  ${CMAKE_SOURCE_DIR}/src/view/window/formideditorwidget.cpp
  ${CMAKE_SOURCE_DIR}/src/view/window/thememanager.cpp
)
target_link_libraries(test_formidvectortables PRIVATE openck_model openck_esm test_stubs Qt6::Test Qt6::Widgets)
target_include_directories(test_formidvectortables PRIVATE
    ${TEST_INCLUDE_DIRS}
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/view/widgets
    ${CMAKE_SOURCE_DIR}/src/view/window
)
openck_add_test(test_formidvectortables)
add_executable(test_recorddatawidgets test_recorddatawidgets.cpp
  ${CMAKE_SOURCE_DIR}/src/view/window/celldatawidget.cpp
  ${CMAKE_SOURCE_DIR}/src/view/window/classdatawidget.cpp
  ${CMAKE_SOURCE_DIR}/src/view/window/dialdatawidget.cpp
  ${CMAKE_SOURCE_DIR}/src/view/window/factdatawidget.cpp
  ${CMAKE_SOURCE_DIR}/src/view/window/hazddatawidget.cpp
  ${CMAKE_SOURCE_DIR}/src/view/window/locationdatawidget.cpp
  ${CMAKE_SOURCE_DIR}/src/view/window/npcrecorddatawidget.cpp
  ${CMAKE_SOURCE_DIR}/src/view/window/packdatawidget.cpp
  ${CMAKE_SOURCE_DIR}/src/view/window/racedatawidget.cpp
  ${CMAKE_SOURCE_DIR}/src/view/window/regndatawidget.cpp
  ${CMAKE_SOURCE_DIR}/src/view/window/sounddatawidget.cpp
  ${CMAKE_SOURCE_DIR}/src/view/window/wthrdatawidget.cpp
)
target_link_libraries(test_recorddatawidgets PRIVATE openck_model openck_esm test_stubs Qt6::Test Qt6::Widgets)
target_include_directories(test_recorddatawidgets PRIVATE
    ${TEST_INCLUDE_DIRS}
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/view
    ${CMAKE_SOURCE_DIR}/src/view/widgets
    ${CMAKE_SOURCE_DIR}/src/view/window
)
openck_add_test(test_recorddatawidgets)
# Generic paste: duplicates the whole record through the undo stack.
# Blank record factory: breadth across the shared record-type list.
# Relationship and asset-path validation rules, plus the save policy hook.
add_executable(test_assetvalidatorrelationships test_assetvalidatorrelationships.cpp)
target_link_libraries(test_assetvalidatorrelationships PRIVATE openck_model openck_esm test_stubs Qt6::Test)
target_include_directories(test_assetvalidatorrelationships PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_assetvalidatorrelationships)
add_executable(test_blankrecordfactory test_blankrecordfactory.cpp)
target_link_libraries(test_blankrecordfactory PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_blankrecordfactory PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_blankrecordfactory)
add_executable(test_recordpaste test_recordpaste.cpp
  ${CMAKE_SOURCE_DIR}/src/model/tools/recordpaste.cpp
)
target_link_libraries(test_recordpaste PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_recordpaste PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_recordpaste)
add_executable(test_recordeditsession test_recordeditsession.cpp)
target_link_libraries(test_recordeditsession PRIVATE openck_view openck_model test_stubs Qt6::Test Qt6::Gui)
target_include_directories(test_recordeditsession PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_recordeditsession)
add_executable(test_editrecordcommand test_editrecordcommand.cpp)
target_link_libraries(test_editrecordcommand PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_editrecordcommand PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_editrecordcommand)

# Editor write-back smoke tests
add_executable(test_editor_writeback test_editor_writeback.cpp)
target_link_libraries(test_editor_writeback PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_editor_writeback PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_editor_writeback)

# Undo stack tests
add_executable(test_undostack test_undostack.cpp)
target_link_libraries(test_undostack PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_undostack PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_undostack)

# Export/Import round-trip tests
add_executable(test_exportimport test_exportimport.cpp)
target_link_libraries(test_exportimport PRIVATE openck_model test_stubs Qt6::Test Qt6::Xml)
target_include_directories(test_exportimport PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_exportimport)

# LOD generator tests
add_executable(test_lodgenerator test_lodgenerator.cpp)
target_link_libraries(test_lodgenerator PRIVATE openck_model test_stubs Qt6::Test Qt6::Gui)
target_include_directories(test_lodgenerator PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_lodgenerator)

# Config paths tests
add_executable(test_configpaths test_configpaths.cpp)
target_link_libraries(test_configpaths PRIVATE openck_esm test_stubs Qt6::Test)
target_include_directories(test_configpaths PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_configpaths)
# test_configpaths used to fail under CTest because the CTest environment did
# not put the Qt DLL directory on PATH. Prepend the Qt6::Core DLL directory so
# the Qt DLLs (Qt6Core/Qt6Test) resolve from anywhere ctest is launched.
# OPENCK_LOG_DIR carries over from openck_add_test for the child env.
set_tests_properties(test_configpaths PROPERTIES
    ENVIRONMENT "PATH=$<TARGET_FILE_DIR:Qt6::Core>;OPENCK_LOG_DIR=${CMAKE_BINARY_DIR}/test-logs"
)

# Shortcut manager tests
add_executable(test_shortcutmanager test_shortcutmanager.cpp)
target_link_libraries(test_shortcutmanager PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_shortcutmanager PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_shortcutmanager)

# Theme manager tests
add_executable(test_thememanager test_thememanager.cpp)
target_link_libraries(test_thememanager PRIVATE openck_view Qt6::Test)
target_include_directories(test_thememanager PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_thememanager)

# Gizmo picking/dragging math tests
add_executable(test_gizmomath test_gizmomath.cpp)
target_link_libraries(test_gizmomath PRIVATE openck_view Qt6::Test)
target_include_directories(test_gizmomath PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_gizmomath)

# NifPyFileWrapper tests
add_executable(test_nifpyfilewrapper test_nifpyfilewrapper.cpp)
target_link_libraries(test_nifpyfilewrapper PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_nifpyfilewrapper PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_nifpyfilewrapper)

# BlenderLauncher tests
add_executable(test_blenderlauncher test_blenderlauncher.cpp)
target_link_libraries(test_blenderlauncher PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_blenderlauncher PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_blenderlauncher)

# ObjectWindow modelPath tests
add_executable(test_objectwindow test_objectwindow.cpp)
target_link_libraries(test_objectwindow PRIVATE openck_view openck_model openck_files test_stubs Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_objectwindow PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_objectwindow)

# CellViewPanel, CellTableModel, and RefrTableModel tests (Phase 2 Parity)
add_executable(test_cellviewpanel test_cellviewpanel.cpp)
target_link_libraries(test_cellviewpanel PRIVATE openck_view openck_model openck_files test_stubs Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_cellviewpanel PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_cellviewpanel)

# Viewport renderer gates: real QOpenGLWidget child on a live context, GLSL 1.30
# programs, and a grabbed framebuffer that must show mesh pixels.
add_executable(test_viewport_render test_viewport_render.cpp)
target_link_libraries(test_viewport_render PRIVATE openck_view openck_model openck_files test_stubs Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_viewport_render PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_viewport_render)

# Per-family viewport mesh gates (Oblivion / Skyrim SE / Starfield)
add_executable(test_viewport_families test_viewport_families.cpp)
target_link_libraries(test_viewport_families PRIVATE openck_view openck_model openck_files test_stubs Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_viewport_families PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_viewport_families)

# Phase 3: canonical Creation Kit menu bar and ADS dock layout
add_executable(test_mainwindow test_mainwindow.cpp)
target_link_libraries(test_mainwindow PRIVATE openck_view openck_model openck_files test_stubs ads::qtadvanceddocking-qt6 Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_mainwindow PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_mainwindow)

# NIF integration tests
add_executable(test_nifintegration test_nifintegration.cpp)
target_link_libraries(test_nifintegration PRIVATE openck_model openck_files test_stubs Qt6::Test)
target_include_directories(test_nifintegration PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_nifintegration)

# Compressed record (zlib) tests
add_executable(test_compressedrecord test_compressedrecord.cpp)
target_link_libraries(test_compressedrecord PRIVATE openck_esm Qt6::Test Qt6::ZlibPrivate)
target_include_directories(test_compressedrecord PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_compressedrecord)

# Starfield ESM direct test (needs a real Starfield.esm ÃƒÂ¢Ã¢â€šÂ¬Ã¢â‚¬Â skips via CTest gate).
add_executable(test_starfieldesm test_starfieldesm.cpp)
target_link_libraries(test_starfieldesm PRIVATE openck_esm Qt6::Test)
target_include_directories(test_starfieldesm PRIVATE ${TEST_INCLUDE_DIRS})
if (EXISTS "C:/XboxGames/Starfield/Content/Data/Starfield.esm")
    openck_add_test(test_starfieldesm)
endif ()

# Ground-truth scan of a real Starfield.esm: every record type observed in
# the master must resolve through CkId::stringToType, and the component
# record-type wiring is cross-checked against what the file actually emits.
add_executable(test_groundtruth test_groundtruth.cpp)
target_link_libraries(test_groundtruth PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_groundtruth PRIVATE ${TEST_INCLUDE_DIRS})
if (EXISTS "C:/XboxGames/Starfield/Content/Data/Starfield.esm")
    openck_add_test(test_groundtruth)
endif ()

# Raw byte-level subrecord round-trip against the first records of a real
# Starfield.esm (skips compressed records; 80% byte-identity gate).
add_executable(test_subrecord_roundtrip test_subrecord_roundtrip.cpp)
target_link_libraries(test_subrecord_roundtrip PRIVATE openck_esm Qt6::Test)
target_include_directories(test_subrecord_roundtrip PRIVATE ${TEST_INCLUDE_DIRS})
if (EXISTS "C:/XboxGames/Starfield/Content/Data/Starfield.esm")
    openck_add_test(test_subrecord_roundtrip)
endif ()

# Throwaway record-structure dumper used to validate the PNDT/CCT binary
# encoders against the real Starfield.esm. Run: test_dumpesm PNDT
add_executable(test_dumpesm test_dumpesm.cpp)
target_link_libraries(test_dumpesm PRIVATE openck_esm Qt6::Core)
target_include_directories(test_dumpesm PRIVATE ${TEST_INCLUDE_DIRS})
# Diagnostic (non-QTest) tool: with no arguments it prints usage and exits 0,
# so it is safe to register (a real dump needs an explicit record tag).
openck_add_test(test_dumpesm)

# PNDRecord binary encoder round-trip against the real Starfield.esm.
# Registered unconditionally: the test QSKIPs when the master is absent and
# honors OPENCK_DATA_DIR at runtime.
add_executable(test_pndrecord test_pndrecord.cpp)
target_link_libraries(test_pndrecord PRIVATE openck_esm Qt6::Test)
target_include_directories(test_pndrecord PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_pndrecord)

# MRPH (Morphable Object) binary encoder round-trip against real Starfield.esm
add_executable(test_morphrecord test_morphrecord.cpp)
target_link_libraries(test_morphrecord PRIVATE openck_esm Qt6::Test)
target_include_directories(test_morphrecord PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_morphrecord)

# Starfield ship composite: GBFM BFCB components + COBJ->FLST->GBFM resolver
add_executable(test_shipcomposite test_shipcomposite.cpp)
target_link_libraries(test_shipcomposite PRIVATE openck_model openck_esm test_stubs Qt6::Test)
target_include_directories(test_shipcomposite PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_shipcomposite)

# Starfield STDT (Star) record: galaxy-map fields + star data component
add_executable(test_starrecord test_starrecord.cpp)
target_link_libraries(test_starrecord PRIVATE openck_esm Qt6::Test)
target_include_directories(test_starrecord PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_starrecord)

# WorldspaceRecord binary encoder round-trip against the real Skyrim.esm.
# Registered unconditionally: the test QSKIPs when the master is absent.
add_executable(test_worldspacerecord test_worldspacerecord.cpp)
target_link_libraries(test_worldspacerecord PRIVATE openck_esm Qt6::Test)
target_include_directories(test_worldspacerecord PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_worldspacerecord)

# BsaArchive (Skyrim SE .bsa) reader.
# Registered unconditionally: each case QSKIPs when its archive is absent.
# Per-game BSA target presets: each game must get the version it expects.
add_executable(test_bsatargets test_bsatargets.cpp)
target_link_libraries(test_bsatargets PRIVATE openck_files openck_esm test_stubs Qt6::Test)
target_include_directories(test_bsatargets PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_bsatargets)
add_executable(test_bsaarchive test_bsaarchive.cpp)
target_link_libraries(test_bsaarchive PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_bsaarchive PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_bsaarchive)

# AssetResolver: archive-aware asset lookup against the user's install.
add_executable(test_assetresolver test_assetresolver.cpp)
target_link_libraries(test_assetresolver PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_assetresolver PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_assetresolver)

# Shipped-mesh load: real indexed geometry and textures from each generation's
# NIF reader. Skips per case when the install is absent.
add_executable(test_nifrealgeometry test_nifrealgeometry.cpp)
target_link_libraries(test_nifrealgeometry PRIVATE openck_files openck_model test_stubs Qt6::Test)
target_include_directories(test_nifrealgeometry PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_heavy_test(test_nifrealgeometry)

# INI reader, resource-archive config, and external-data collection planning.
# Self-contained: builds its own archives and INI files, so it needs no game
# install -- which matters because the collection logic is about what is missing
# from a mod, something no shipped archive can demonstrate.
add_executable(test_externaldata test_externaldata.cpp)
target_link_libraries(test_externaldata PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_externaldata PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_externaldata)

# Creation Kit configuration and EditorColors.xml inspector test
add_executable(test_ckconfiginspector test_ckconfiginspector.cpp)
target_link_libraries(test_ckconfiginspector PRIVATE openck_files test_stubs Qt6::Test)
target_include_directories(test_ckconfiginspector PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_ckconfiginspector)

# Diagnostic: scan archives for .btd terrain samples (test_scanbtd [dataDir]).
add_executable(test_scanbtd test_scanbtd.cpp)
target_link_libraries(test_scanbtd PRIVATE openck_model test_stubs Qt6::Core)
target_include_directories(test_scanbtd PRIVATE ${TEST_INCLUDE_DIRS})
# Always exits 0 (reports "no such dir" when the data dir is absent).
openck_add_test(test_scanbtd)

# Diagnostic: probe a Starfield mesh BA2 for hknp markers (test_meshprobe [ba2]).
add_executable(test_meshprobe test_meshprobe.cpp)
target_link_libraries(test_meshprobe PRIVATE openck_model test_stubs Qt6::Core)
target_include_directories(test_meshprobe PRIVATE ${TEST_INCLUDE_DIRS})
# Always exits 0 (reports "open failed" when the archive is absent).
openck_add_test(test_meshprobe)

# Diagnostic: find/extract files in a BA2 by path substring (Ãƒâ€šÃ‚Â§8.3: resolve
# the external .mesh paths shipped BSGeometry blocks carry).
# Not registered with CTest (needs a real game install).
add_executable(test_meshresolve test_meshresolve.cpp)
target_link_libraries(test_meshresolve PRIVATE openck_model test_stubs Qt6::Core)
target_include_directories(test_meshresolve PRIVATE ${TEST_INCLUDE_DIRS})

# Diagnostic: subrecord-level diff of a source plugin against its untouched
# round-trip save (test_subrecord_diff <source> <saved>). Exit 0 = identical.
add_executable(test_subrecord_diff test_subrecord_diff.cpp)
target_link_libraries(test_subrecord_diff PRIVATE openck_esm Qt6::Core)
target_include_directories(test_subrecord_diff PRIVATE ${TEST_INCLUDE_DIRS})
# Not registered with CTest by default ÃƒÂ¢Ã¢â€šÂ¬Ã¢â‚¬Â needs a real Starfield install.

# Full-scale untouched round-trip gate (REMAINING.md Ãƒâ€šÃ‚Â§1.2). Standalone CLI,
# driven by tools/nightly-roundtrip.ps1 ÃƒÂ¢Ã¢â€šÂ¬Ã¢â‚¬Â far too slow for CTest.
add_executable(test_fullscale_roundtrip test_fullscale_roundtrip.cpp)
target_link_libraries(test_fullscale_roundtrip PRIVATE openck_model test_stubs Qt6::Core)
target_include_directories(test_fullscale_roundtrip PRIVATE ${TEST_INCLUDE_DIRS})

# Dumps this build's block boundaries for a NIF so they can be diffed against the
# reference reader. A diagnostic, not a test: its input is a .nif on disk and the
# useful output is the offsets, not an exit code.
add_executable(nifwalkdump ../tools/nifwalkdump.cpp)
target_link_libraries(nifwalkdump PRIVATE openck_files Qt6::Core)
target_include_directories(nifwalkdump PRIVATE ${TEST_INCLUDE_DIRS})

# Reports what NifParser loads for a NIF (nodes, shapes, vertices, triangles,
# and whether any node transform is non-identity). A diagnostic, not a test:
# the input is a .nif on disk and the useful output is the counts.
add_executable(nifgeomprobe ../tools/nifgeomprobe.cpp)
target_link_libraries(nifgeomprobe PRIVATE openck_files Qt6::Core)
target_include_directories(nifgeomprobe PRIVATE ${TEST_INCLUDE_DIRS})

# BTDX v2 GNRL writer round-trip (create -> open/extract).
add_executable(test_ba2write test_ba2write.cpp)
target_link_libraries(test_ba2write PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_ba2write PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_ba2write)

# BTDX DX10 (texture) reader: real Starfield v2 (zlib) and v3 (LZ4) archives.
# Archive tests skip unless OPENCK_TEST_BA2_DIR points at a texture BA2 folder.
add_executable(test_ba2dx10 test_ba2dx10.cpp)
target_link_libraries(test_ba2dx10 PRIVATE openck_model test_stubs Qt6::Test Qt6::Gui)
target_include_directories(test_ba2dx10 PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_ba2dx10)

# SSE BSA writer round-trip + name-hash validation against the real archive.
add_executable(test_bsawrite test_bsawrite.cpp)
target_link_libraries(test_bsawrite PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_bsawrite PRIVATE ${TEST_INCLUDE_DIRS})
# The hash test self-skips when the real Skyrim SE archive is not present.
openck_add_test(test_bsawrite)

# ESL support: FormIdCompactor remap + LightMaster file-flag round-trip.
add_executable(test_esl test_esl.cpp)
target_link_libraries(test_esl PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_esl PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_esl)

# BtdTerrain: real Starfield .btd (BTDB) reader against the Terrain BA2.
add_executable(test_btdterrain test_btdterrain.cpp)
target_link_libraries(test_btdterrain PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_btdterrain PRIVATE ${TEST_INCLUDE_DIRS})
if (EXISTS "C:/XboxGames/Starfield/Content/Data/Starfield - Terrain01.ba2")
    openck_add_test(test_btdterrain)
endif ()

# HknpPhysicsSystem: decode a real Starfield bhkPhysicsSystem collision block.
add_executable(test_hknpphysicssystem test_hknpphysicssystem.cpp)
target_link_libraries(test_hknpphysicssystem PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_hknpphysicssystem PRIVATE ${TEST_INCLUDE_DIRS})
if (EXISTS "C:/XboxGames/Starfield/Content/Data/Starfield - Meshes01.ba2")
    openck_add_test(test_hknpphysicssystem)
endif ()

# XwmaDecoder: decodes a real Skyrim voice .fuz's xWMA audio to PCM via WMF.
add_executable(test_xwmadecoder test_xwmadecoder.cpp)
target_link_libraries(test_xwmadecoder PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_xwmadecoder PRIVATE ${TEST_INCLUDE_DIRS})
if (EXISTS "C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content/Data/Skyrim - Voices_en0.bsa")
    openck_add_test(test_xwmadecoder)
endif ()

# ArchiveBrowserDialog: browse a real Skyrim BSA, filter/search entries, and
# the PCM->WAV writer used by voice preview.
add_executable(test_archivebrowser test_archivebrowser.cpp)
target_link_libraries(test_archivebrowser PRIVATE openck_view openck_model test_stubs Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_archivebrowser PRIVATE ${TEST_INCLUDE_DIRS})
# Self-skips in initTestCase when the user's Skyrim SE archive is missing.
openck_add_test(test_archivebrowser)

# Header parsing robustness tests
add_executable(test_headerparsing test_headerparsing.cpp)
target_link_libraries(test_headerparsing PRIVATE openck_esm Qt6::Test)
target_include_directories(test_headerparsing PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_headerparsing)

# FormComponents container tests
add_executable(test_component test_component.cpp)
target_link_libraries(test_component PRIVATE openck_esm Qt6::Test)
target_include_directories(test_component PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_component)

# EditorProperty leaf-type tests (value/setValue roundtrips)
add_executable(test_editorproperty test_editorproperty.cpp)
target_link_libraries(test_editorproperty PRIVATE openck_esm Qt6::Test)
target_include_directories(test_editorproperty PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_editorproperty)

# Component lifecycle tests (clone / copyFrom / isEqualTo / mergeWith)
add_executable(test_editor_lifecycle test_editor_lifecycle.cpp)
target_link_libraries(test_editor_lifecycle PRIVATE openck_esm Qt6::Test)
target_include_directories(test_editor_lifecycle PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_editor_lifecycle)

# QtFormDialog + QtFormDialogManager tests (dedup, closeAll, factory).
# We compile the dialog/widget sources directly here rather than link
# openck_view, because openck_view currently pulls in the (pre-existing
# broken) landscapeeditor.cpp which would otherwise block this test.
add_executable(test_qtformdialog test_qtformdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/view/window/qtformdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/view/window/qtformdialogmanager.cpp
    ${CMAKE_SOURCE_DIR}/src/view/window/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/src/view/widgets/editorpropertygrid.cpp
    ${CMAKE_SOURCE_DIR}/src/view/widgets/formcomponentwidget.cpp
    ${CMAKE_SOURCE_DIR}/src/view/widgets/formpickerwidget.cpp
)
target_link_libraries(test_qtformdialog PRIVATE openck_model openck_esm test_stubs Qt6::Test Qt6::Widgets)
target_include_directories(test_qtformdialog PRIVATE
    ${TEST_INCLUDE_DIRS}
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/view
    ${CMAKE_SOURCE_DIR}/src/view/widgets
    ${CMAKE_SOURCE_DIR}/src/view/window
)
openck_add_test(test_qtformdialog)


# Fits the Skyrim 1.5 / Oblivion NiTransformData layout against real blocks.
# Byte-exact NIF round-trip over a whole shipped mesh archive.
add_executable(test_nifroundtriparchive test_nifroundtriparchive.cpp)
target_link_libraries(test_nifroundtriparchive PRIVATE openck_files openck_esm test_stubs Qt6::Test)
target_include_directories(test_nifroundtriparchive PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_heavy_test(test_nifroundtriparchive)
add_executable(test_ntdlayout test_ntdlayout.cpp)
target_link_libraries(test_ntdlayout PRIVATE openck_files Qt6::Test)
target_include_directories(test_ntdlayout PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_ntdlayout)
# Bethesda NIF container: locks the block header layout against shipped files.
add_executable(test_nifblockfile test_nifblockfile.cpp)
target_link_libraries(test_nifblockfile PRIVATE openck_files Qt6::Test)
target_include_directories(test_nifblockfile PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_nifblockfile)

# Tier 3 component tests
add_executable(test_tier3_components test_tier3_components.cpp)
target_link_libraries(test_tier3_components PRIVATE openck_esm Qt6::Test)
target_include_directories(test_tier3_components PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_tier3_components)

# Specialized editor widget tests
add_executable(test_editor_widgets test_editor_widgets.cpp)
target_link_libraries(test_editor_widgets PRIVATE openck_view openck_model test_stubs Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_editor_widgets PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_editor_widgets)

add_executable(test_scripteditor test_scripteditor.cpp)
target_link_libraries(test_scripteditor PRIVATE openck_view openck_esm Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_scripteditor PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_scripteditor)

# CREA editor widget + QtFormDialogManager factory tests
add_executable(test_creatureeditor test_creatureeditor.cpp)
target_link_libraries(test_creatureeditor PRIVATE openck_view openck_model test_stubs Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_creatureeditor PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_creatureeditor)

# CellMapView math tests
add_executable(test_cellviewcanvas test_cellviewcanvas.cpp)
target_link_libraries(test_cellviewcanvas PRIVATE openck_view Qt6::Test)
target_include_directories(test_cellviewcanvas PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_cellviewcanvas)

# Warnings dock widget tests
add_executable(test_warningsdock test_warningsdock.cpp)
target_link_libraries(test_warningsdock PRIVATE openck_view openck_model test_stubs Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_warningsdock PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_warningsdock)

# Preview window dock widget tests (Dialog 315)
add_executable(test_previewwindowdock test_previewwindowdock.cpp)
target_link_libraries(test_previewwindowdock PRIVATE openck_view openck_model openck_files test_stubs Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_previewwindowdock PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_previewwindowdock)

# PACK/WRLD/LCTN specialized editor widgets
add_executable(test_specialized_widgets test_specialized_widgets.cpp)
target_link_libraries(test_specialized_widgets PRIVATE openck_view openck_model test_stubs Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_specialized_widgets PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_specialized_widgets)

# NavmRecord load/save round-trip
add_executable(test_navmrecord test_navmrecord.cpp)
target_link_libraries(test_navmrecord PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_navmrecord PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_navmrecord)
# NavMesh toolkit algorithms: adjacency, analyze/check, weld, connect, T-junction removal
add_executable(test_navmeshtoolkit test_navmeshtoolkit.cpp)
target_link_libraries(test_navmeshtoolkit PRIVATE openck_view openck_model openck_files test_stubs Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_navmeshtoolkit PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_navmeshtoolkit)

# ScenRecord load/save round-trip
add_executable(test_scenrecord test_scenrecord.cpp)
target_link_libraries(test_scenrecord PRIVATE openck_esm test_stubs Qt6::Test)
target_include_directories(test_scenrecord PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_scenrecord)

# CellRecord load/save round-trip (XCLW water plane support)
add_executable(test_cellrecord test_cellrecord.cpp)
target_link_libraries(test_cellrecord PRIVATE openck_esm test_stubs Qt6::Test)
target_include_directories(test_cellrecord PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_cellrecord)

# Landscape brush definitions (.lbr JSON loading + operations)
add_executable(test_brushdefinition test_brushdefinition.cpp)
target_link_libraries(test_brushdefinition PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_brushdefinition PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_brushdefinition)

# Brush alpha texture masks (.dds stencils for landscape brushes)
add_executable(test_brushalphamask test_brushalphamask.cpp)
target_link_libraries(test_brushalphamask PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_brushalphamask PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_brushalphamask)

# Icon generation renderer (context sizes, light rig, Blender invocation)
add_executable(test_iconrenderer test_iconrenderer.cpp)
target_link_libraries(test_iconrenderer PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_iconrenderer PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_iconrenderer)

# Real plugin compaction: form-ID renumbering + reference re-pointing
add_executable(test_plugincompactor test_plugincompactor.cpp)
target_link_libraries(test_plugincompactor PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_plugincompactor PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_plugincompactor)

# xtexconv texture conversion rules (Textures_Settings*.json)
add_executable(test_textureconversionrules test_textureconversionrules.cpp)
target_link_libraries(test_textureconversionrules PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_textureconversionrules PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_textureconversionrules)

# Master file management ([MMS] ini section + free-ID allocation)
add_executable(test_mastermanagement test_mastermanagement.cpp)
target_link_libraries(test_mastermanagement PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_mastermanagement PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_mastermanagement)

# Landscape autopaint (height/slope band texture assignment)
add_executable(test_autopainter test_autopainter.cpp)
target_link_libraries(test_autopainter PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_autopainter PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_autopainter)

# EFSH effect shader record typed DATA subrecord round-trip
add_executable(test_efshrecord test_efshrecord.cpp)
target_link_libraries(test_efshrecord PRIVATE openck_esm test_stubs Qt6::Test)
target_include_directories(test_efshrecord PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_efshrecord)

# Round-trips for the 12 missing record types (RELA, DEBR, HAZD, SHOU,
# CLFM, ANIO, ARTV, ECZN, IPCT, IPDS, MUST, REVB).
add_executable(test_missingrecords test_missingrecords.cpp)
target_link_libraries(test_missingrecords PRIVATE openck_esm test_stubs Qt6::Test)
target_include_directories(test_missingrecords PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_missingrecords)

# IMGS record typed DATA parsing (48 modifier floats + 6 zone colors)
add_executable(test_imgsrecord test_imgsrecord.cpp)
target_link_libraries(test_imgsrecord PRIVATE openck_esm test_stubs Qt6::Test)
target_include_directories(test_imgsrecord PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_imgsrecord)

# Dictionary-based spell checker (script/dialogue editors)
add_executable(test_spellchecker test_spellchecker.cpp)
target_link_libraries(test_spellchecker PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_spellchecker PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_spellchecker)

# BSMaterial shader property graph (TextureSet slots, blenders, SSS)
add_executable(test_materialpropertygraph test_materialpropertygraph.cpp)
target_link_libraries(test_materialpropertygraph PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_materialpropertygraph PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_materialpropertygraph)

# LCTN location record linked-reference round-trip (XNAM/LNAM)
add_executable(test_locationrecord test_locationrecord.cpp)
target_link_libraries(test_locationrecord PRIVATE openck_esm test_stubs Qt6::Test)
target_include_directories(test_locationrecord PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_locationrecord)

# Simplygon-style mesh LOD pipeline config (GenerationConfig.json)
add_executable(test_meshlodconfig test_meshlodconfig.cpp)
target_link_libraries(test_meshlodconfig PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_meshlodconfig PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_meshlodconfig)

# Terrain-block cutting (heightmap region cut/insert with edge blending)
add_executable(test_terrainblock test_terrainblock.cpp)
target_link_libraries(test_terrainblock PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_terrainblock PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_terrainblock)

# M25: New Worldspace builder, multi-cell heightmap import, brush seam stitch + undo
add_executable(test_worldspace_builder test_worldspace_builder.cpp)
target_link_libraries(test_worldspace_builder PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_worldspace_builder PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_worldspace_builder)

# M26: bi-directional door linker, foliage/prop scatter brush, road/path painter
add_executable(test_worldauthoring test_worldauthoring.cpp)
target_link_libraries(test_worldauthoring PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_worldauthoring PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_worldauthoring)

# M42: procedural landscape generator (biomes, erosion, river/coast, auto-road, scatter, NavMesh, undo/redo)
add_executable(test_procedurallandscape test_procedurallandscape.cpp)
target_link_libraries(test_procedurallandscape PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_procedurallandscape PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_procedurallandscape)

# M43: clean built-in RPG & Shooter game shells with outdoor starter assets & procedural landscapes
add_executable(test_m43_game_shells test_m43_game_shells.cpp)
target_link_libraries(test_m43_game_shells PRIVATE openck_model openck_files test_stubs Qt6::Test)
target_include_directories(test_m43_game_shells PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_m43_game_shells)

# M47 (Track C): procedural tileable terrain DDS diffuse + Sobel normal maps
add_executable(test_proceduraltextures test_proceduraltextures.cpp)
target_link_libraries(test_proceduraltextures PRIVATE openck_model openck_files test_stubs Qt6::Test)
target_include_directories(test_proceduraltextures PRIVATE ${TEST_INCLUDE_DIRS})
target_compile_definitions(test_proceduraltextures PRIVATE NOMINMAX)
openck_add_test(test_proceduraltextures)

# M34: editor UI dialog screenshots, NavMesh overlay, isolated launch, migration QA
add_executable(test_m34_ui_qa test_m34_ui_qa.cpp)
target_link_libraries(test_m34_ui_qa PRIVATE openck_view openck_model openck_files test_stubs ads::qtadvanceddocking-qt6 Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_m34_ui_qa PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_m34_ui_qa)

# M28: full end-to-end creator acceptance (TES5 tools + TES3 smoke + zero-Qt export)
add_executable(test_creator_e2e test_creator_e2e.cpp)
target_link_libraries(test_creator_e2e PRIVATE openck_model openck_files test_stubs Qt6::Test)
target_include_directories(test_creator_e2e PRIVATE ${TEST_INCLUDE_DIRS})
if(WIN32)
    target_compile_definitions(test_creator_e2e PRIVATE NOMINMAX)
endif()
openck_add_test(test_creator_e2e)

# M31: reusable TES3 -> TES5 migration engine, report, split LAND/XTEL, headless engine check
add_executable(test_tes3to5migrator test_tes3to5migrator.cpp)
target_link_libraries(test_tes3to5migrator PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_tes3to5migrator PRIVATE ${TEST_INCLUDE_DIRS})
if(WIN32)
    target_compile_definitions(test_tes3to5migrator PRIVATE NOMINMAX)
endif()
openck_add_test(test_tes3to5migrator)

# Papyrus LSP client transport (Content-Length framing + JSON-RPC)
add_executable(test_papyruslanguageserver test_papyruslanguageserver.cpp)
target_link_libraries(test_papyruslanguageserver PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_papyruslanguageserver PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_papyruslanguageserver)

# Papyrus remote debugger wire protocol (port 20548, command/response)
add_executable(test_papyrusremotedebugger test_papyrusremotedebugger.cpp)
target_link_libraries(test_papyrusremotedebugger PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_papyrusremotedebugger PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_papyrusremotedebugger)

# External audio pipeline tools (LipGenerator/FaceFX/Wwise/RoboVoicer)
add_executable(test_audiopipelinetools test_audiopipelinetools.cpp)
target_link_libraries(test_audiopipelinetools PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_audiopipelinetools PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_audiopipelinetools)

# Scene timeline phase-model editing semantics
add_executable(test_scenetimeline test_scenetimeline.cpp)
target_link_libraries(test_scenetimeline PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_scenetimeline PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_scenetimeline)

# Behavior/animation node-graph model (nodes, edges, hit-testing)
add_executable(test_nodegraph test_nodegraph.cpp)
target_link_libraries(test_nodegraph PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_nodegraph PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_nodegraph)

# Animation event validation (event-name -> animation-type sets)
add_executable(test_animationeventvalidator test_animationeventvalidator.cpp)
target_link_libraries(test_animationeventvalidator PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_animationeventvalidator PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_animationeventvalidator)

# Blend-tree weights + variable assignment nodes
add_executable(test_blendtreemodel test_blendtreemodel.cpp)
target_link_libraries(test_blendtreemodel PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_blendtreemodel PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_blendtreemodel)

# Terrain overlay masks (.tif/.dds biome/settlement stencils)
add_executable(test_terrainoverlaymask test_terrainoverlaymask.cpp)
target_link_libraries(test_terrainoverlaymask PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_terrainoverlaymask PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_terrainoverlaymask)

# Physics collision shape generation (AABB, convex hull, decimation)
add_executable(test_collisionshapegenerator test_collisionshapegenerator.cpp)
target_link_libraries(test_collisionshapegenerator PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_collisionshapegenerator PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_collisionshapegenerator)

# FBX -> NIF import settings + Blender pipeline (AssetWatcher pattern)
add_executable(test_fbximporter test_fbximporter.cpp)
target_link_libraries(test_fbximporter PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_fbximporter PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_fbximporter)

# Starfield planet (PNDT) definition model (biomes, traits, resources)
add_executable(test_planetdefinition test_planetdefinition.cpp)
target_link_libraries(test_planetdefinition PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_planetdefinition PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_planetdefinition)

# PlanetDefinition <-> PndRecord binary codec (validated vs real Starfield.esm)
add_executable(test_planetcodec test_planetcodec.cpp)
target_link_libraries(test_planetcodec PRIVATE openck_model openck_esm test_stubs Qt6::Test)
target_include_directories(test_planetcodec PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_planetcodec)

# Starfield creature (CCT) attach-point model
add_executable(test_creatureattachpoints test_creatureattachpoints.cpp)
target_link_libraries(test_creatureattachpoints PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_creatureattachpoints PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_creatureattachpoints)

# NIF per-vertex skinning: blend core, skin block codec, synthetic load link
add_executable(test_nifskinning test_nifskinning.cpp)
target_link_libraries(test_nifskinning PRIVATE openck_model openck_files openck_esm test_stubs Qt6::Test)
target_include_directories(test_nifskinning PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_nifskinning)

# BTD land-texture files (per-quad texture indices)
add_executable(test_btdfile test_btdfile.cpp)
target_link_libraries(test_btdfile PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_btdfile PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_btdfile)

# Bethesda.net plugin upload client (login/logout/upload)
add_executable(test_bnetclient test_bnetclient.cpp)
target_link_libraries(test_bnetclient PRIVATE openck_model test_stubs Qt6::Test Qt6::Network)
target_include_directories(test_bnetclient PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_bnetclient)

# Object Window .filter file support (data-driven keyword filtering)
add_executable(test_objectwindowfilter test_objectwindowfilter.cpp)
target_link_libraries(test_objectwindowfilter PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_objectwindowfilter PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_objectwindowfilter)

# Phase 12.2: Blender live-sync bridge (scene resolution, export verification)
add_executable(test_blenderbridge test_blenderbridge.cpp)
target_link_libraries(test_blenderbridge PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_blenderbridge PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_blenderbridge)

# AssetVersionStore: NIF and Blender snapshot backup, comparison, and reversible rollback
add_executable(test_assetversionstore test_assetversionstore.cpp)
target_link_libraries(test_assetversionstore PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_assetversionstore PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_assetversionstore)

# Phase 10: plugin record diff / text export / 3-way merge
add_executable(test_plugindiff test_plugindiff.cpp)
target_link_libraries(test_plugindiff PRIVATE openck_model Qt6::Test)
target_include_directories(test_plugindiff PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_plugindiff)

add_executable(test_gitintegration test_gitintegration.cpp)
target_link_libraries(test_gitintegration PRIVATE openck_model Qt6::Test)
target_include_directories(test_gitintegration PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_gitintegration)

# CTDA conditions (PACK/SCEN/DIAL/INFO/QUST)
add_executable(test_conditionrecord test_conditionrecord.cpp)
target_link_libraries(test_conditionrecord PRIVATE openck_esm test_stubs Qt6::Test)
target_include_directories(test_conditionrecord PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_conditionrecord)

# VMAD subrecords (Papyrus scripts/properties on QUST/INFO/KEYM/etc.)
add_executable(test_vmad test_vmad.cpp)
target_link_libraries(test_vmad PRIVATE openck_esm test_stubs Qt6::Test)
target_include_directories(test_vmad PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_vmad)

# Mod-manager detection (MO2 INI / Vortex JSON parsing)
add_executable(test_modmanager test_modmanager.cpp)
target_link_libraries(test_modmanager PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_modmanager PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_modmanager)

# OBScript lexer
add_executable(test_obscript test_obscript.cpp)
target_link_libraries(test_obscript PRIVATE openck_esm Qt6::Test)
target_include_directories(test_obscript PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_obscript)

add_executable(test_obscriptparser test_obscriptparser.cpp)
target_link_libraries(test_obscriptparser PRIVATE openck_esm Qt6::Test)
target_include_directories(test_obscriptparser PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_obscriptparser)

add_executable(test_obscriptbinder test_obscriptbinder.cpp)
target_link_libraries(test_obscriptbinder PRIVATE openck_esm Qt6::Test)
target_include_directories(test_obscriptbinder PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_obscriptbinder)

add_executable(test_obscriptcompiler test_obscriptcompiler.cpp)
target_link_libraries(test_obscriptcompiler PRIVATE openck_esm Qt6::Test)
target_include_directories(test_obscriptcompiler PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_obscriptcompiler)

add_executable(test_obscripttypechecker test_obscripttypechecker.cpp)
target_link_libraries(test_obscripttypechecker PRIVATE openck_esm Qt6::Test)
target_include_directories(test_obscripttypechecker PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_obscripttypechecker)

add_executable(test_obscriptcatalog test_obscriptcatalog.cpp)
target_link_libraries(test_obscriptcatalog PRIVATE openck_esm Qt6::Test)
target_include_directories(test_obscriptcatalog PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_obscriptcatalog)

add_executable(test_packagesemantics test_packagesemantics.cpp)
target_link_libraries(test_packagesemantics PRIVATE openck_esm Qt6::Test)
target_include_directories(test_packagesemantics PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_packagesemantics)

add_executable(test_nifanimation test_nifanimation.cpp)
target_link_libraries(test_nifanimation PRIVATE openck_view openck_files openck_model test_stubs Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_nifanimation PRIVATE ${TEST_INCLUDE_DIRS} ${CMAKE_SOURCE_DIR}/src/view/window)
openck_add_test(test_nifanimation)

# Game-family detection + per-game record dispatch
add_executable(test_gameformat test_gameformat.cpp)
target_link_libraries(test_gameformat PRIVATE openck_esm Qt6::Test)
target_include_directories(test_gameformat PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_gameformat)

# Real multi-game ESM parsing (Starfield / FO4 / Morrowind masters)
add_executable(test_multigame test_multigame.cpp)
target_link_libraries(test_multigame PRIVATE openck_esm Qt6::Test)
target_include_directories(test_multigame PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_multigame)

# Cross-game archive conversion (BSA 0x67/0x69 <-> BA2), real-data gate on
# the Oblivion GOTY install.
add_executable(test_archiveconverter test_archiveconverter.cpp)
target_link_libraries(test_archiveconverter PRIVATE openck_model Qt6::Test)
target_include_directories(test_archiveconverter PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_archiveconverter)

# Lip-sync (.lip) semantics — real-data gate on the Skyrim voice BSA, which
# is where the game actually stores .fuz = lip + audio.
add_executable(test_lipsync test_lipsync.cpp)
target_link_libraries(test_lipsync PRIVATE openck_files Qt6::Test)
target_include_directories(test_lipsync PRIVATE ${TEST_INCLUDE_DIRS} ${CMAKE_SOURCE_DIR}/libs/files/ba2 ${CMAKE_SOURCE_DIR}/libs/files/audio)
openck_add_test(test_lipsync)

# Cross-game record migration (shared TES4 codes, EditorID collision policy).
add_executable(test_recordmigrator test_recordmigrator.cpp)
target_link_libraries(test_recordmigrator PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_recordmigrator PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_recordmigrator)

# TES3 (Morrowind) reader ground-truth tests against the real Morrowind.esm
# (16-byte record headers, 4-byte subrecord sizes, fixed-size strings).
add_executable(test_tes3 test_tes3.cpp)
target_link_libraries(test_tes3 PRIVATE openck_esm Qt6::Test)
target_include_directories(test_tes3 PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_tes3)

# TES3 (Morrowind) generic record load/save round-trip against the real
# Morrowind.esm (byte-identical) plus per-type record counts.
add_executable(test_tes3roundtrip test_tes3roundtrip.cpp)
target_link_libraries(test_tes3roundtrip PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_tes3roundtrip PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_tes3roundtrip)

# TES3 DATA-subrecord layout survey + typed-layout conformance (real
# Morrowind.esm when present; synthetic edit round-trip always runs).
add_executable(test_tes3data test_tes3data.cpp)
target_link_libraries(test_tes3data PRIVATE openck_esm Qt6::Test)
target_include_directories(test_tes3data PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_tes3data)

# Placed-reference extraction from real Morrowind.esm CELL records: parsed FRMR
# group counts + base-object -> model resolution (exterior + interior samples).
add_executable(test_tes3cellrefs test_tes3cellrefs.cpp)
target_link_libraries(test_tes3cellrefs PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_tes3cellrefs PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_tes3cellrefs)

# Structured-save fidelity gate (record save() vs source body, verbatim bypassed)
add_executable(test_structuredfidelity test_structuredfidelity.cpp)
target_link_libraries(test_structuredfidelity PRIVATE openck_esm Qt6::Test)
target_include_directories(test_structuredfidelity PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_heavy_test(test_structuredfidelity)

# PACK record with typed CTDA conditions
add_executable(test_packagerecord test_packagerecord.cpp)
target_link_libraries(test_packagerecord PRIVATE openck_esm test_stubs Qt6::Test)
target_include_directories(test_packagerecord PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_packagerecord)

# Minimal ZIP writer (crash diagnostics bundles)
add_executable(test_zipwriter test_zipwriter.cpp)
target_link_libraries(test_zipwriter PRIVATE openck_files test_stubs Qt6::Test)
target_include_directories(test_zipwriter PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_zipwriter)

# Validation report export (xEdit-style TSV)
add_executable(test_reportexport test_reportexport.cpp)
target_link_libraries(test_reportexport PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_reportexport PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_reportexport)

# Reference batch action utilities (move/snap/scale/flag/rotation)
add_executable(test_referencebatchactions test_referencebatchactions.cpp)
target_link_libraries(test_referencebatchactions PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_referencebatchactions PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_referencebatchactions)

# Crash handler install + stack-trace/bundle smoke (no crash induced)
add_executable(test_crashhandler test_crashhandler.cpp)
target_link_libraries(test_crashhandler PRIVATE openck_files test_stubs Qt6::Test)
target_include_directories(test_crashhandler PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_crashhandler)

# CSV Snippets template engine (.Import= directives + field accessors)
add_executable(test_csvsnippet test_csvsnippet.cpp)
target_link_libraries(test_csvsnippet PRIVATE openck_files test_stubs Qt6::Test)
target_include_directories(test_csvsnippet PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_csvsnippet)

# Git repository wrapper (Check In/Out VCS)
add_executable(test_gitrepository test_gitrepository.cpp)
target_link_libraries(test_gitrepository PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_gitrepository PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_gitrepository)

# PerforceRepository: p4 CLI wrapper (skips when p4 is not on PATH).
add_executable(test_perforcerepository test_perforcerepository.cpp)
target_link_libraries(test_perforcerepository PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_perforcerepository PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_perforcerepository)

# Preview primitive mesh generator (cube/cylinder/plane/sphere)
add_executable(test_primitivemeshgenerator test_primitivemeshgenerator.cpp)
target_link_libraries(test_primitivemeshgenerator PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_primitivemeshgenerator PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_primitivemeshgenerator)

# Papyrus script flag file parser (.flg)
add_executable(test_scriptflagfile test_scriptflagfile.cpp)
target_link_libraries(test_scriptflagfile PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_scriptflagfile PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_scriptflagfile)

# Papyrus project file parser (.ppj)
add_executable(test_papyrusproject test_papyrusproject.cpp)
target_link_libraries(test_papyrusproject PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_papyrusproject PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_papyrusproject)

# Particle projectile variable bindings (.pofx-style JSON)
add_executable(test_particleprojectilebindings test_particleprojectilebindings.cpp)
target_link_libraries(test_particleprojectilebindings PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_particleprojectilebindings PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_particleprojectilebindings)

# OPAL procedural placement list parser (.opl)
add_executable(test_opallist test_opallist.cpp)
target_link_libraries(test_opallist PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_opallist PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_opallist)

# DDS texture decoder (BC1/2/3/4/5 + uncompressed)
add_executable(test_matfile test_matfile.cpp)
target_link_libraries(test_matfile PRIVATE openck_files test_stubs Qt6::Test)
target_include_directories(test_matfile PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_matfile)

add_executable(test_ddsdecoder test_ddsdecoder.cpp)
target_link_libraries(test_ddsdecoder PRIVATE openck_files test_stubs Qt6::Test)
target_include_directories(test_ddsdecoder PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_ddsdecoder)

# Papyrus compiler diagnostic parsing (structured grammar)
add_executable(test_papyruscompiler test_papyruscompiler.cpp)
target_link_libraries(test_papyruscompiler PRIVATE openck_view openck_model test_stubs Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_papyruscompiler PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_papyruscompiler)

# Particle LOD presets (ParticlesLODPresets.json)
add_executable(test_particleslodpresets test_particleslodpresets.cpp)
target_link_libraries(test_particleslodpresets PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_particleslodpresets PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_particleslodpresets)

# Particle effect bundle (.pofx)
add_executable(test_particlebundle test_particlebundle.cpp)
target_link_libraries(test_particlebundle PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_particlebundle PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_particlebundle)

# Headless particle simulation core
add_executable(test_particlesimulation test_particlesimulation.cpp)
target_link_libraries(test_particlesimulation PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_particlesimulation PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_particlesimulation)

# Starfield-specific feature-slot models (REMAINING.md 3.8)
add_executable(test_starfieldtools test_starfieldtools.cpp)
target_link_libraries(test_starfieldtools PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_starfieldtools PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_starfieldtools)

# Headless CLI (export/info commands)
add_executable(test_cli test_cli.cpp)
target_link_libraries(test_cli PRIVATE openck_esm test_stubs Qt6::Test)
target_include_directories(test_cli PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_cli)

# Landscape texture-layer slope influence + material opacity
add_executable(test_texturelayer test_texturelayer.cpp)
target_link_libraries(test_texturelayer PRIVATE openck_view openck_model test_stubs Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_texturelayer PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_texturelayer)

# .fuz voice-over container parser (LIPF + audio chunks)
add_executable(test_fuzparser test_fuzparser.cpp)
target_link_libraries(test_fuzparser PRIVATE openck_files test_stubs Qt6::Test)
target_include_directories(test_fuzparser PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_fuzparser)

# Partial .facefx actor container parser (type table + node names)
add_executable(test_facefxactor test_facefxactor.cpp)
target_link_libraries(test_facefxactor PRIVATE openck_files test_stubs Qt6::Test)
target_include_directories(test_facefxactor PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_facefxactor)

# Partial .ffxanim container parser (magic + header + record table)
add_executable(test_facefxanim test_facefxanim.cpp)
target_link_libraries(test_facefxanim PRIVATE openck_files test_stubs Qt6::Test)
target_include_directories(test_facefxanim PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_facefxanim)

# TES3 record data widget + tes3MappedCodes round-trip + T3: factory key
add_executable(test_tes3recorddatawidget test_tes3recorddatawidget.cpp)
target_link_libraries(test_tes3recorddatawidget PRIVATE openck_view openck_model test_stubs Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_tes3recorddatawidget PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_tes3recorddatawidget)

# Scene (SCEN) phase timeline model
add_executable(test_scenephasemodel test_scenephasemodel.cpp)
target_link_libraries(test_scenephasemodel PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_scenephasemodel PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_scenephasemodel)

# Papyrus type checker (property/member access, array length)
add_executable(test_papyrustypechecker test_papyrustypechecker.cpp)
target_link_libraries(test_papyrustypechecker PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_papyrustypechecker PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_papyrustypechecker)

# BSMaterial layered material rule templates
add_executable(test_materialruletemplate test_materialruletemplate.cpp)
target_link_libraries(test_materialruletemplate PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_materialruletemplate PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_materialruletemplate)

# Material compiler: applies a rule template to a slot map and resolves textures
add_executable(test_materialcompiler test_materialcompiler.cpp)
target_link_libraries(test_materialcompiler PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_materialcompiler PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_materialcompiler)

# AssetTool/TextureTool/NifSkse CLI detection, invocation, and packaging pipeline
add_executable(test_assettoolcli test_assettoolcli.cpp)
target_link_libraries(test_assettoolcli PRIVATE openck_model test_stubs Qt6::Test)
target_include_directories(test_assettoolcli PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_assettoolcli)

# MaterialRecord SLTS texture-slot subrecord round-trip
add_executable(test_materialrecord test_materialrecord.cpp)
target_link_libraries(test_materialrecord PRIVATE openck_esm test_stubs Qt6::Test)
target_include_directories(test_materialrecord PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_materialrecord)

# Material Editor widget: template combo, slot table, save writes textureSlots
add_executable(test_materialeditor test_materialeditor.cpp)
target_link_libraries(test_materialeditor PRIVATE openck_view openck_model openck_files test_stubs Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_materialeditor PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_materialeditor)

# Asset Version History UI + LiveSyncDialog + NifViewportWidget save/revert + Preferences MaxRevisions
add_executable(test_assethistorydialog test_assethistorydialog.cpp)
target_link_libraries(test_assethistorydialog PRIVATE openck_view openck_model openck_files test_stubs Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_assethistorydialog PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_assethistorydialog)

# Helper that writes a minimal test plugin for manual CLI verification
add_executable(make_testplugin make_testplugin.cpp)
target_link_libraries(make_testplugin PRIVATE openck_esm test_stubs Qt6::Core)
target_include_directories(make_testplugin PRIVATE ${TEST_INCLUDE_DIRS})

# ObScript VM bytecode interpreter + InfoRecord SCTX round-trip
add_executable(test_obscriptvm test_obscriptvm.cpp)
target_link_libraries(test_obscriptvm PRIVATE openck_model openck_esm openck_files test_stubs Qt6::Test Qt6::Core)
target_include_directories(test_obscriptvm PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_obscriptvm)

# Standalone Game Exporter, GameOwnershipGuard, GameTemplate & GameRuntimeState
add_executable(test_gameexporter test_gameexporter.cpp)
target_link_libraries(test_gameexporter PRIVATE openck_model openck_esm openck_files test_stubs Qt6::Test Qt6::Core Qt6::Gui)
target_include_directories(test_gameexporter PRIVATE ${TEST_INCLUDE_DIRS})
target_compile_definitions(test_gameexporter PRIVATE OPENCK_VERSION="${PROJECT_VERSION}")
if(WIN32)
    target_compile_definitions(test_gameexporter PRIVATE NOMINMAX)
endif()
openck_add_test(test_gameexporter)

# Phase 1: GameProject, RecentProjectsStore & GameProjectValidator
add_executable(test_gameproject test_gameproject.cpp)
target_link_libraries(test_gameproject PRIVATE openck_model openck_esm openck_files test_stubs Qt6::Test Qt6::Core)
target_include_directories(test_gameproject PRIVATE ${TEST_INCLUDE_DIRS})
if(WIN32)
    target_compile_definitions(test_gameproject PRIVATE NOMINMAX)
endif()
openck_add_test(test_gameproject)

# Phase 3: Papyrus Runtime VM (unified ScriptHostInterface)
add_executable(test_papyrusvm test_papyrusvm.cpp)
target_link_libraries(test_papyrusvm PRIVATE openck_model openck_esm openck_files test_stubs Qt6::Test Qt6::Core)
target_include_directories(test_papyrusvm PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_papyrusvm)

# Skyrim SE Papyrus PEX 3.2 writer & fragment compiler
add_executable(test_pexwriter test_pexwriter.cpp)
target_link_libraries(test_pexwriter PRIVATE openck_esm test_stubs Qt6::Test Qt6::Core)
target_include_directories(test_pexwriter PRIVATE ${TEST_INCLUDE_DIRS})
openck_add_test(test_pexwriter)

# M23 Play-in-Editor controller: argument builder, exit pose JSON, live subprocess
add_executable(test_piecontroller test_piecontroller.cpp)
target_link_libraries(test_piecontroller PRIVATE openck_view openck_model openck_files test_stubs Qt6::Test Qt6::Widgets Qt6::OpenGL OpenGL32)
target_include_directories(test_piecontroller PRIVATE ${TEST_INCLUDE_DIRS})
if(WIN32)
    target_compile_definitions(test_piecontroller PRIVATE NOMINMAX)
endif()
openck_add_test(test_piecontroller)

# M36: Editor (Qt) <-> Engine (zero-Qt) loader parity.
add_executable(test_editor_engine_parity test_editor_engine_parity.cpp)
target_link_libraries(test_editor_engine_parity PRIVATE openck_model openck_files test_stubs openck_world openck_lz4 Qt6::Core Qt6::Gui)
target_include_directories(test_editor_engine_parity PRIVATE ${TEST_INCLUDE_DIRS})
if(WIN32)
    target_compile_definitions(test_editor_engine_parity PRIVATE NOMINMAX)
    target_link_libraries(test_editor_engine_parity PRIVATE psapi)
endif()
openck_add_test(test_editor_engine_parity)

# M49 (Track F): save schema v2 migration, Win32 CrashHandler, Unicode paths, Blender round-trip audit
add_executable(test_m49_hardening test_m49_hardening.cpp ../engine/src/CrashHandler.cpp)
target_link_libraries(test_m49_hardening PRIVATE openck_game openck_world openck_physics openck_model openck_files test_stubs Qt6::Test)
target_include_directories(test_m49_hardening PRIVATE ${TEST_INCLUDE_DIRS} ${CMAKE_SOURCE_DIR}/engine)
target_compile_definitions(test_m49_hardening PRIVATE NOMINMAX OPENCK_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
if(WIN32)
    target_link_libraries(test_m49_hardening PRIVATE psapi)
endif()
openck_add_test(test_m49_hardening)

add_executable(test_scen_editor test_scen_editor.cpp
    ../src/view/window/sceneditorwidget.cpp
    ../src/view/window/scenetimelinewidget.cpp
    ../src/view/window/rawsubrecordwidget.cpp
    ../src/model/tools/scenephasemodel.cpp
)
target_link_libraries(test_scen_editor PRIVATE openck_files test_stubs Qt6::Widgets Qt6::Test)
target_include_directories(test_scen_editor PRIVATE ${TEST_INCLUDE_DIRS})
target_compile_definitions(test_scen_editor PRIVATE NOMINMAX)
openck_add_test(test_scen_editor)

add_executable(test_m52_editors test_m52_editors.cpp
    ../src/view/window/imgseditorwidget.cpp
    ../src/view/window/efsheditorwidget.cpp
    ../src/view/window/rawsubrecordwidget.cpp
)
target_link_libraries(test_m52_editors PRIVATE openck_files test_stubs Qt6::Widgets Qt6::Test)
target_include_directories(test_m52_editors PRIVATE ${TEST_INCLUDE_DIRS})
target_compile_definitions(test_m52_editors PRIVATE NOMINMAX)
openck_add_test(test_m52_editors)

add_executable(test_m53_authoring test_m53_authoring.cpp)
target_link_libraries(test_m53_authoring PRIVATE openck_model openck_files test_stubs Qt6::Gui Qt6::Test)
target_include_directories(test_m53_authoring PRIVATE ${TEST_INCLUDE_DIRS})
target_compile_definitions(test_m53_authoring PRIVATE NOMINMAX)
openck_add_test(test_m53_authoring)

add_executable(test_m55_fo4_sf_authoring test_m55_fo4_sf_authoring.cpp)
target_link_libraries(test_m55_fo4_sf_authoring PRIVATE openck_model openck_files test_stubs Qt6::Gui Qt6::Test)
target_include_directories(test_m55_fo4_sf_authoring PRIVATE ${TEST_INCLUDE_DIRS})
target_compile_definitions(test_m55_fo4_sf_authoring PRIVATE NOMINMAX)
openck_add_test(test_m55_fo4_sf_authoring)

# Convenience target that builds every test executable.
#
# The list of dependencies is derived from the tests CTest will actually run
# rather than kept by hand. A hand-kept list silently went stale: tests added
# after it was written were never added to it, so building `all_tests` finished
# without rebuilding them, and the suite then reported a pass using stale
# executables. Anything registered through openck_add_test()/
# openck_add_heavy_test() is now included automatically, forever.
get_property(OPENCK_CTEST_TARGETS DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY TESTS)

# Standalone tools that are deliberately not CTest tests, so they cannot appear
# in the list above even though a "build the test exes" target should make them.
set(OPENCK_STANDALONE_TOOLS
    make_testplugin
    nifwalkdump
    nifgeomprobe
    test_fullscale_roundtrip
    test_meshresolve
    test_subrecord_diff)

foreach(_opt_test IN ITEMS test_starfieldesm test_groundtruth test_subrecord_roundtrip test_btdterrain test_hknpphysicssystem test_xwmadecoder)
    if(TARGET ${_opt_test} AND NOT ${_opt_test} IN_LIST OPENCK_CTEST_TARGETS)
        list(APPEND OPENCK_STANDALONE_TOOLS ${_opt_test})
    endif()
endforeach()

add_custom_target(all_tests DEPENDS copy_ads_dll
    ${OPENCK_CTEST_TARGETS}
    ${OPENCK_STANDALONE_TOOLS})

# Deploy the Qt runtime the *tests* need next to the test executables.
#
# windeployqt only ever ran against openck.exe, so it deployed the closure of the
# modules the app links. The tests additionally link Qt6::Test, which openck.exe
# does not, so Qt6Test.dll was never copied. Every test exe then died during load
# with STATUS_DLL_NOT_FOUND (0xC0000135) unless Qt happened to be on PATH - a
# failure that reads like a broken build but is really a missing deployment step,
# and it has been rediscovered far too often. Deploying over the test exes as
# well puts the union of both closures in place.
#
# The exe list is derived from the same CTest-derived set as `all_tests` rather
# than kept by hand, for the same reason: a hand-kept list goes stale silently.
#
# This is driven off a stamp file so it only re-runs when a test executable
# actually changes. windeployqt is slow enough that running it on every build
# would be felt, and a deployment step that fires on every build is one people
# start skipping. The stamp is per-config: the exes are per-config too, so one
# shared stamp would let a Debug build skip its own deployment because Release
# had just refreshed it.
#
# Note --no-opengl-sw is deliberately NOT passed: the view tests (test_mainwindow
# and friends) construct QOpenGLWidget docks, and when no hardware context is
# available Qt falls back to opengl32sw.dll. With the flag the DLL was never
# deployed and those tests died mid-run with 0xc000041d (unhandled user-callback
# exception) inside QOpenGLContext creation - a "crash" that is purely a missing
# runtime file. 20 MB next to the test exes is cheap insurance.
if(WIN32 AND WINDEPLOYQT_EXECUTABLE)
    set(OPENCK_QT_RUNTIME_STAMP "${CMAKE_BINARY_DIR}/qt-test-runtime-$<CONFIG>.stamp")
    set(OPENCK_QT_DEPLOY_EXES "")
    set(OPENCK_QT_FIRST_TEST_TARGET "")
    foreach(target IN LISTS OPENCK_CTEST_TARGETS)
        if(TARGET ${target})
            list(APPEND OPENCK_QT_DEPLOY_EXES "$<TARGET_FILE:${target}>")
            if(NOT OPENCK_QT_FIRST_TEST_TARGET)
                set(OPENCK_QT_FIRST_TEST_TARGET ${target})
            endif()
        endif()
    endforeach()

    if(OPENCK_QT_DEPLOY_EXES)
        add_custom_command(
            OUTPUT "${OPENCK_QT_RUNTIME_STAMP}"
            COMMAND "${WINDEPLOYQT_EXECUTABLE}"
                --no-translations --no-system-d3d-compiler
                --dir "$<TARGET_FILE_DIR:${OPENCK_QT_FIRST_TEST_TARGET}>"
                ${OPENCK_QT_DEPLOY_EXES}
            COMMAND ${CMAKE_COMMAND} -E touch "${OPENCK_QT_RUNTIME_STAMP}"
            DEPENDS ${OPENCK_CTEST_TARGETS}
            COMMENT "Deploying Qt6 runtime DLLs for test executables (Qt6::Test, opengl-sw, ...)"
            VERBATIM
        )
        add_custom_target(deploy_qt_test_runtime ALL
            DEPENDS "${OPENCK_QT_RUNTIME_STAMP}")
        add_dependencies(all_tests deploy_qt_test_runtime)
    endif()
endif()

# Guard against the staleness coming back in a new form: a test_* executable
# that neither CTest nor the standalone list knows about would be silently left
# out of the build, which is exactly the failure this target is meant to prevent.
# This reads the directory's target list, so it only sees targets declared above
# it: keep this block last in the file and add new tests above it.
get_property(OPENCK_DIR_TARGETS DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
             PROPERTY BUILDSYSTEM_TARGETS)
set(OPENCK_UNCOVERED_TARGETS)
foreach(target IN LISTS OPENCK_DIR_TARGETS)
    if(NOT target MATCHES "^test_")
        continue()
    endif()
    get_target_property(target_type ${target} TYPE)
    if(NOT target_type STREQUAL "EXECUTABLE")
        continue()
    endif()
    if(target IN_LIST OPENCK_CTEST_TARGETS OR target IN_LIST OPENCK_STANDALONE_TOOLS)
        continue()
    endif()
    list(APPEND OPENCK_UNCOVERED_TARGETS ${target})
endforeach()
if(OPENCK_UNCOVERED_TARGETS)
    string(REPLACE ";" ", " OPENCK_UNCOVERED_TEXT "${OPENCK_UNCOVERED_TARGETS}")
    message(FATAL_ERROR
        "all_tests would not build: ${OPENCK_UNCOVERED_TEXT}. Register each with "
        "openck_add_test()/openck_add_heavy_test(), or add it to "
        "OPENCK_STANDALONE_TOOLS if it is deliberately not a CTest test.")
endif()

# Vendored libogg self-tests are registered with CTest (external/ogg) but the
# subdirectory is EXCLUDE_FROM_ALL, so nothing built them: CTest reported them
# "Not Run" on a clean CI build. Pull them into all_tests so a test build
# produces the executables CTest looks for.
if(TARGET test_bitwise)
    add_dependencies(all_tests test_bitwise test_framing)
endif()
