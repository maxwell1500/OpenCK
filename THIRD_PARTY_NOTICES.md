# Third-Party Notices

OpenCK itself is licensed under the GNU General Public License v3.0; see
`LICENSE`. The distributed Windows build also contains the following
components. Their licenses apply to those components, not to OpenCK's own
source.

| Component | License | Notes |
|---|---|---|
| Qt 6.5.x (Core, Gui, Widgets, Network, OpenGL, OpenGLWidgets, Xml, Svg, 3D) | LGPL-3.0 / GPL-3.0 / commercial | Dynamically linked. Users may replace the Qt DLLs in `bin/`. Source: <https://download.qt.io/archive/qt/6.5/> |
| Qt Advanced Docking System | LGPL-2.1 | Vendored under `external/ads/Qt-Advanced-Docking-System`; full text installed as `licenses/ADS-LGPL-2.1.txt`. |
| Blender 4.2.5 | GPL-3.0-or-later | Bundled under `bin/blender/`; Blender's full third-party license tree is installed alongside it. |
| NifTools Blender add-on | See the add-on's `LICENSE` file | Installed with the bundled Blender add-on. |
| libogg 1.3.5 | BSD-3-Clause | Full text installed as `licenses/libogg-BSD-3-Clause.txt`. |
| libvorbis 1.3.7 | BSD-3-Clause | Full text installed as `licenses/libvorbis-BSD-3-Clause.txt`. |
| stb_vorbis | Public domain / MIT | See the license block at the end of `external/stb_vorbis.c` in the source distribution. |

OpenCK source, including the exact third-party source used for this build:
<https://github.com/maxwell1500/OpenCK>.

This file is a notice, not legal advice. Release builds should be reviewed
against the final bundled component list before publication.
