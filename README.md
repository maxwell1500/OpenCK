# OpenCK

**OpenCK** is an open-source replacement for Bethesda Game Studios' Creation Kit, written in C++ using the Qt framework. It is heavily inspired by the **OpenCS** project developed by the OpenMW team for Morrowind.

## Quick Start

- **Build**: See [docs/BUILD.md](docs/BUILD.md)
- **Usage**: See [docs/USER_GUIDE.md](docs/USER_GUIDE.md)
- **Architecture**: See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)
- **Roadmap**: See [parity.md](parity.md)
- **Status / remaining work**: See [REMAINING.md](REMAINING.md)
- **Changelog**: See [CHANGELOG.md](CHANGELOG.md)

## Supported Games

- Skyrim (Legendary / Special / Anniversary Edition)
- Oblivion
- Morrowind
- Fallout 3
- Fallout: New Vegas
- Fallout 4
- Starfield

End-to-end fixture coverage on the release machine is Skyrim SE, Fallout 4,
Oblivion Remastered, Morrowind, and Starfield. Fallout 3, Fallout: New Vegas,
and Skyrim LE share the Gamebryo reader path but were not installed for this
release's fixture matrix; treat them as format-supported, not
release-verified.

## Features

### Editors & UI
- Object Window with 3-level hierarchical tree, filtering, and generic copy/paste for all record types
- Search dialog with multi-criteria find and generic record editing
- Cell View 2D map canvas with pan/zoom/select/marquee
- Render Window with gizmo transform tools (translate/rotate/scale)
- Landscape editor with texture layers, heightmap import/export, autopaint
- NavMesh editor with mesh check, cleaning, vertex welding, and T-junction removal
- Archive Browser for BSA and BA2 (both general and DX10 texture) archives with previews
- Data-driven record editing via the component/property architecture (`QtFormDialog`)

### File Formats
- ESM/ESP binary reader and writer (Morrowind through Starfield)
- BA2 archive reader/writer: general (GNRL) and DX10 texture archives, zlib and Starfield v3 LZ4
- BSA archive reader/writer (SSE v0x69)
- NIF loading/preview via bundled NifTools
- Papyrus scripting: prevalidator, type checker, language server, remote debugger

### Data & Tooling
- Plugin load order and active-plugin management
- ESL / light-master authoring with form-ID renumbering (`FormIdCompactor`, `PluginCompactor`)
- Bashed patch generation, asset validation, dependency scanning
- Version control integration (Git / Perforce)
- Batch rename, asset conversion, LOD generation, report export

## Build & Test

The registered CTest suite has 168 targets covering record formats,
components, archive readers/writers, undo, viewport rendering, and tooling.
Run it from the build directory:

```powershell
ctest --output-on-failure
```

`openck --cli selftest` runs every QTest executable and skips the three
standalone diagnostics that require explicit arguments
(`test_fullscale_roundtrip`, `test_meshresolve`, `test_subrecord_diff`).

## License

GNU General Public License v3.0 — See [LICENSE](LICENSE) for details.
