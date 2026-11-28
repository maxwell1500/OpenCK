# Changelog

All notable changes to OpenCK are documented here. This project follows
[semantic versioning](https://semver.org). Version numbers come from
`project(openck VERSION ...)` in `CMakeLists.txt`; each release tag matches
`CPACK_PACKAGE_VERSION` so the installer filename aligns with the tag.

## [Unreleased]

## [1.1.0] - 2026-11-27

### Added
- **Parallel ESM Loading & Zero-Copy Zlib Decompression**:
  `Data::loadAllParallel()` parses top-level GRUPs concurrently across CPU cores using
  memory-mapped slices and reused `z_stream` buffers, backed by `QHash`-indexed collections.
- **Per-Cell Deferred `REFR` Materialization & `GRUP` Parent Indexing**:
  `ESMReader::buildRecordIndex()` tracks enclosing `WRLD` and `CELL` `GRUP` FormIDs during
  master indexing, and `Data::ensureCellRefsLoaded()` materializes only the selected cell's
  placed references on demand without loading all ~2M master `REFR`s.
- **Starfield `OMOD` Template Mesh Resolution**:
  `Data::resolveOmodTemplateModel()` loads referenced `OMOD` records on demand from deferred
  masters and prioritizes `Receiver`/`Body` meshes over placeholder dummy receiver NIFs
  (e.g. `Lawgiver` -> `Weapons\Lawgiver\lawgiver1.nif`).
- **Option C Hybrid UI Overhaul & OG Creation Kit Cell View Layout**:
  Added `CommandPaletteDialog`, `IconHelper`, refined dark theme, and kept **Cell View**
  visible in the right dock area (moving Inspector and 3D Preview to bottom tabs) with
  automatic `zoomToFit()` framing on Object Window single-click.
- **Professional Modal Loading Popups**:
  Upgraded `LoaderDialog` with indeterminate indexing feedback and advisory messaging, and
  added a modal **Loading Records** progress popup for large deferred master loads
  (`Data::ensureTypeLoaded()`).
- **Bundled Blender Discovery**:
  `BlenderLauncher::getCommonBlenderPaths()` now searches relative to the application
  directory for bundled Blender installations.
- **Real NIF geometry for every supported game.** The Gamebryo reader now
  parses Skyrim SE / Fallout 4 inline-triangle shapes (`BSTriShape`,
  `BSSubIndexTriShape`, `BSMeshLODTriShape`), their shader properties and
  `BSShaderTextureSet` slots, the Fallout 4 `.bgsm`/`.bgem` material files, the
  Oblivion / Skyrim LE `NiTriShape`/`NiTriStrips` + `NiTexturingProperty` chain,
  and NetImmerse 4.x containers (Morrowind), whose block boundaries are now
  recovered by walking every 4.x payload. Shipped meshes from all five games load
  with indexed geometry and their diffuse texture instead of falling back to a
  preview cube.
- `NifParser::lastError()` / `NifViewportWidget::lastLoadError()`: a rejected NIF
  now says why, and the Preview Window banner appends
  `- model failed to load: <reason>` instead of reporting a successful empty
  load.
- `BgsmFile`: decodes the diffuse/normal/smoothspec slots of a Fallout 4
  `.bgsm`/`.bgem` material, resolved through `AssetResolver`.

- **Creation Kit Parity: Exterior 3x3 Terrain Grid & Navigation**:
  `LandRecord::cellX/cellY` are now properly assigned from the enclosing Cell-Children
  GRUP, enabling terrain heightmap loading, bilinear height sampling, and Drop-to-Ground
  across all exterior cells. The viewport now stages a contiguous 3x3 exterior neighborhood
  ring. Selecting a new Worldspace in Cell View immediately resets and stages the new worldspace
  in the 3D Render Window, backed by O(1) worldspace cell hashing.
- **Universal Form Editor Header & Save Integrity**:
  `QtFormDialog` now exposes a pinned non-scrolling header with Editor ID, Form ID, and flags.
  `EditRecordCommand` synchronizes `Collection` editor ID indexes on rename with full undo/redo.
  Edit sessions now support multi-commit `Apply` workflows without discarding subsequent changes.
  Component comparison in `EditRecordCommand::hasChanged()` prevents silent dropping of component-only edits.
  `CellDataWidget` is registered for `CELL`, `CreatureDataWidget` edits mutate the working record,
  and `TACT` and `GMST` forms are fully editable from the Object Window.
- **Navmesh Adjacency, Papyrus CLI, Strings Serialization & BA2 Packaging**:
  Committing navmesh edits now rebuilds `NVCA` adjacent triangle indices via `NavMeshTools::rebuildAdjacency`.
  `PapyrusCompiler` arguments now strictly align with standard Bethesda `PapyrusCompiler.exe` syntax.
  Plugins with `Localised` flag set now write compiled `.STRINGS`, `.ILSTRINGS`, and `.DLSTRINGS` tables to disk.
  BA2 archive creation now supports Fallout 4 (BTDX v1) in addition to Starfield.
### Fixed
- **BSA archives with the Skyrim SE "embed file names" flag (0x100) lost the
  leading name of every file**, so the compressed payload was decoded from the
  wrong offset. Shipped `Skyrim - Textures*.bsa` set that flag and is now read
  correctly. Oblivion also sets 0x100 but does not embed names; the reader now
  applies the embedded-name step only to BSA v0x69, so Oblivion entries no
  longer fail `readData`.
- **Tiny compressed ESM records were left undecoded.** The zlib probe required
  the compressed payload to be smaller than the uncompressed size; a 30-byte
  record that expands to 38 bytes failed that test and desynced the following
  subrecords. The reader now validates the full zlib CMF/FLG header instead.
- **Starfield v6 QUST records lost `VMAD` on save.** `QuestRecord` now keeps the
  raw VMAD payload when structured unpack rejects it, so untouched records
  round-trip byte-identically.
- `openck --cli selftest` skips the standalone diagnostics that require
  arguments (`test_fullscale_roundtrip`, `test_meshresolve`,
  `test_subrecord_diff`) instead of reporting them as failures.
- **The NSIS installer omitted Qt's plugin trees.** The install rules now ship
  `platforms/`, `styles/`, `imageformats/`, `generic/`, `iconengines/`,
  `networkinformation/`, `tls/`, the ADS DLL, `opengl32sw.dll`, the OpenCK
  license, and third-party license notices.
- The Preview Window's texture lookup now goes through the archives on the same
  path the Cell View uses, and falls back from a NIF's `.tga` reference to the
  `.dds` sibling the Morrowind archive actually ships.
- The Gamebryo header parser accepts the Fallout 4 export-string variant (four
  strings, no unknown int) alongside Skyrim SE's three and Starfield's four plus
  int.
- Node-family blocks (`BSFadeNode`, `BSTreeNode`, `BSMultiBoundNode`, ...) parse
  through the shared `NiNode` prefix instead of being skipped, so their children
  are reachable.
- **Talking Activator (`TACT`) support across Skyrim and Fallout 4.** `TactRecord`
  loads `MODL` via `TESModel_Component`, exposes models to the Object Window
  under Activator, and resolves real 3D geometry in Cell View and Preview
  (Shrine of Clavicus Vile, Dark Brotherhood Black Door, Vault 111 consoles,
  intercoms, radios, loudspeakers).
- **Actor reference (`ACHR`) placement and editing in Cell View.** `AchrRecord`
  extracts `baseId`, world position, rotation, and scale from `NAME`, `DATA`, and
  `XSCL`; `MainWindow::loadCellIntoViewport` renders placed actor references across
  all cell views, and viewport gizmo transformations update both in-memory state
  and raw `DATA`/`XSCL` payloads with full undo/redo support.
- **3D Model path resolution and preview for Projectiles (`PROJ`), Explosions (`EXPL`),
  Grass (`GRAS`), Head Parts (`HDPT`), Apparatus (`APPA`), Armor Addons (`ARMA`), and
  Hair (`HAIR`).** Extracted model paths non-destructively, preserving verbatim raw
  subrecord replay on save; wired into `ObjectWindowModel::getRecordModelPath`,
  `Data::getModelPathForFormId` (including deferred master loading), and `PreviewWindowDock`
  archive extraction.

### Data fidelity — all five game masters round-trip clean

- **Untouched saves are now payload-identical for every installed game
  generation.** `test_fullscale_roundtrip` reports zero differing records for
  `Oblivion.esm` (1,167,016), `Skyrim.esm` (869,687), `Fallout4.esm` (1,549,276),
  and `Starfield.esm` (3,829,246); `Morrowind.esm` remains byte-identical at
  48,295 records.
- **Record header flags are preserved.** `Record<T>` now stores the original
  header flags at load and re-emits them on save, so compressed/deleted flags
  no longer disappear from untouched records.
- **Width and order fixes** for records whose save path previously rewrote
  fewer bytes or reordered subrecords: `SOUN` (`SNDD` 36-byte struct),
  `BOOK`/`INGR`/`LIGH`/`APPA` (`DATA` width variants), `STAT` (`MNAM` LOD list),
  `TREE` (optional `FNAM`/`DATA`), `LAND` (`VHGT` 1096-byte payload, RGB
  `VCLR`, 256-byte `VTEX`), `SCOL`, `CREA`, `CLFM`, `LVSP`, `SHOU`, `RELA`,
  `SCPT` (`SCHR` vs `SCHD`, non-NUL-terminated `SCTX`), and `PERK`
  (`FNAM` is an icon path, not flags; localized `FULL` preserved).
- `TESAIForm_Component` preserves the full `AIDT` payload, including the
  12-byte Oblivion and 20-byte Fallout 4 variants.
- Xbox auto-detection now finds locale-nested installs
  (`Morrowind GOTY English/Data Files`, `Oblivion GOTY English/Data`) and the
  Oblivion Remastered `Dev/ObvData/Data` layout.
- `openck --cli info` no longer aborts on large plugins; its load guard now
  covers 3.8M-record masters.
- Added regression coverage: `test_configpaths` nested-install detection,
  `test_objectwindow` CREA/SCOL model paths, `test_ba2dx10` Fallout 4 texture
  BA2 extraction, and generalized `test_fullscale_roundtrip` to all main
  masters.

## [1.0.0] - 2026-08-12

First release. All tracked closing phases in `REMAINING.md`
are complete (Phases A-G).

### Added
- **ESM/ESP editing** for Morrowind, Oblivion, Skyrim, Fallout 4 and
  Starfield plugin files via the component-property architecture: every
  record exposes its subrecords as typed `EditorProperty` leaves, so the
  form dialog is fully data-driven.
- **FormIdCompactor** (ESL conversion): remaps owned record FormIDs into the
  0x000-0xFFF light-master range, rewriting typed members, the FO4/Starfield
  placed-reference table (XAPR/XLKR/XLRT/XTEL/XLYR/XMSP/XRFG/XMBR/XASP/XEZN/
  XLRL plus Starfield-only XLCN/XTNM/XPCK/XPCS/XLIB/XATR/XNDP/XSAD/XCZR/XCZC/
  TODD/GNAM/HNAM/JNAM/XCOL/XLOC/XVL2/XLMS/XPDO/XPLK) and the Starfield LCTN
  rebuild arrays (ACPR/LCPR/RCPR/ACUR/LCUR/RCUR/ACUN/LCUN/RCUN/ACSR/LCSR/
  RCSR/ACID/LCID/ACEP/LCEP/ACEC/LCEC/RCEC). XPRM treated as FormID-free
  (verified against xEdit `wbDefinitionsSF1` + real `Starfield.esm` dumps).
- **hknp physics** convex-shape block decode and encode (`HknpPhysicsSystem`),
  with an in-memory round-trip test.
- **BA2 archives**: read + write (General/DDS), Starfield mesh BA2 v2 readable.
- **NavMesh auto-gen**: grid-based generator plus NIF-based
  `NavMeshGenerator` with a tuned voxel filter (agentHeight/stepHeight
  headroom model) and an acceptance signal (`NavMesh::cells`).
- **Qt6 UI**: dockable Object Window / Cell View / Render Windows
  (QtAdvancedDocking, LGPL shared lib), Form Dialog with
  Basic / Components / Keywords / Data tabs, FACT/HAZD/REGN editor wizards,
  render preview mesh picker / pivot display / floor grid / camera presets,
  window-layout save/load, export templates for 30 record types, behavior
  graph editor with JSON save/load (`*.ngraph`).
- **Tests menu + headless self-test**: `openck --cli selftest` runs every
  `test_*.exe`, and the app's Tests menu streams the results into a log
  viewer.

### Changed
- QtFormDialog opens records in tabbed form; window-layout actions wired.
- Installer version is derived from the single `project(... VERSION ...)`
  declaration so tag, installer filename, and CPack metadata stay in sync.

### Fixed
- ESL compaction of REFR placed-reference layouts corrected to documented
  xEdit layouts (XAPR/XLRT/XTEL count prefixes removed; XPRD/XCNT/XMBO/XNAM
  entries that are not FormIDs dropped).
- Release CI gate green end-to-end (configure, build, tests, NSIS installer).

### Known limitations
- **SCEN PHDA** (Phase E4): audited against all three shipped games with SCEN
  (Skyrim SE 1706 records, Starfield 7613, Fallout 4 3568) — none contain a
  `PHDA` subrecord; all use the new-generation scene schema. PHDA is a
  classic-format vestige with no live payloads, so no PHDA encoder is
  shipped. Raw-subrecord round-trip is byte-exact.
