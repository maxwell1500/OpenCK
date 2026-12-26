"""Headless Blender Python audit script for OpenCK NIF round-trip QA.

Invocation:
    blender.exe --background --python audit_blender_roundtrip.py -- \
        --input <path.nif> --output <report.json> [--no-export]
"""

import argparse
import importlib
import json
import os
import sys
import tempfile
import traceback
import warnings


def _parse_args():
    argv = sys.argv
    if "--" in argv:
        argv = argv[argv.index("--") + 1 :]
    else:
        argv = []
    parser = argparse.ArgumentParser(description="Audit NIF import/export round-trip in headless Blender.")
    parser.add_argument("--input", required=True, help="Path to input .nif file.")
    parser.add_argument("--output", required=True, help="Path to JSON report output file.")
    parser.add_argument("--no-export", action="store_true", help="Skip round-trip export step.")
    return parser.parse_args(argv)


def _format_version(ver):
    if isinstance(ver, (tuple, list)):
        return ".".join(str(part) for part in ver)
    return str(ver) if ver else ""


def _clear_scene_objects(bpy):
    for obj in list(bpy.data.objects):
        bpy.data.objects.remove(obj, do_unlink=True)
    for mesh in list(bpy.data.meshes):
        if mesh.users == 0:
            bpy.data.meshes.remove(mesh)


def _find_niftools_version(addon_utils):
    try:
        for mod in addon_utils.modules():
            if getattr(mod, "__name__", "") == "io_scene_niftools":
                bl_info = getattr(mod, "bl_info", {}) or {}
                return _format_version(bl_info.get("version"))
    except Exception:
        pass
    try:
        mod = importlib.import_module("io_scene_niftools")
        bl_info = getattr(mod, "bl_info", {}) or {}
        return _format_version(bl_info.get("version"))
    except Exception:
        return ""


def _write_report(output_path, report):
    abs_out = os.path.abspath(output_path)
    parent = os.path.dirname(abs_out)
    if parent:
        os.makedirs(parent, exist_ok=True)
    with open(abs_out, "w", encoding="utf-8") as fh:
        json.dump(report, fh, indent=2)
        fh.write("\n")


def main():
    args = _parse_args()
    report = {
        "blender_version": "",
        "niftools_present": False,
        "niftools_version": "",
        "import_ok": False,
        "export_ok": False,
        "mesh_count": 0,
        "vertex_count": 0,
        "errors": [],
        "warnings": [],
    }

    try:
        import bpy
        import addon_utils

        report["blender_version"] = str(getattr(bpy.app, "version_string", ""))

        with warnings.catch_warnings(record=True) as caught:
            warnings.simplefilter("always")

            # Verify io_scene_niftools add-on presence and enable if disabled.
            try:
                enabled_default, loaded_now = addon_utils.check("io_scene_niftools")
                if not loaded_now:
                    addon_utils.enable("io_scene_niftools", default_set=False, persistent=False)
                    enabled_default, loaded_now = addon_utils.check("io_scene_niftools")
                if loaded_now:
                    report["niftools_present"] = True
                    report["niftools_version"] = _find_niftools_version(addon_utils)
                else:
                    # Fallback direct import probe (e.g. non-standard addon layout)
                    mod = importlib.import_module("io_scene_niftools")
                    if hasattr(mod, "register"):
                        mod.register()
                    report["niftools_present"] = True
                    bl_info = getattr(mod, "bl_info", {}) or {}
                    report["niftools_version"] = _format_version(bl_info.get("version"))
            except Exception as exc:
                report["niftools_present"] = False
                report["errors"].append(f"niftools load/register failed: {exc}\n{traceback.format_exc()}")

            input_path = os.path.abspath(args.input)
            if not os.path.isfile(input_path):
                report["errors"].append(f"input NIF file not found: {input_path}")
            elif report["niftools_present"]:
                _clear_scene_objects(bpy)

                # Attempt NIF import.
                try:
                    import_op = getattr(getattr(bpy.ops, "import_scene", None), "nif", None)
                    if import_op is None:
                        raise RuntimeError("bpy.ops.import_scene.nif operator is not registered")
                    result = import_op(filepath=input_path)
                    if "FINISHED" in result:
                        report["import_ok"] = True
                    else:
                        report["errors"].append(f"import_scene.nif returned {result}")
                except Exception as exc:
                    report["import_ok"] = False
                    report["errors"].append(f"NIF import failed: {exc}\n{traceback.format_exc()}")

                mesh_objects = [obj for obj in bpy.data.objects if obj.type == "MESH" and obj.data is not None]
                report["mesh_count"] = len(mesh_objects)
                report["vertex_count"] = sum(len(obj.data.vertices) for obj in mesh_objects)

                # Optional round-trip export to a temporary directory.
                if report["import_ok"] and not args.no_export:
                    try:
                        export_op = getattr(getattr(bpy.ops, "export_scene", None), "nif", None)
                        if export_op is None:
                            raise RuntimeError("bpy.ops.export_scene.nif operator is not registered")
                        with tempfile.TemporaryDirectory(prefix="openck_nif_rt_") as tmpdir:
                            export_path = os.path.join(tmpdir, "roundtrip.nif")
                            for obj in bpy.data.objects:
                                obj.select_set(obj.type == "MESH")
                            if mesh_objects:
                                bpy.context.view_layer.objects.active = mesh_objects[0]
                            result = export_op(filepath=export_path)
                            if "FINISHED" in result and os.path.isfile(export_path) and os.path.getsize(export_path) > 0:
                                report["export_ok"] = True
                            else:
                                report["errors"].append(
                                    f"export_scene.nif returned {result} (exists={os.path.isfile(export_path)})"
                                )
                    except Exception as exc:
                        report["export_ok"] = False
                        report["errors"].append(f"NIF export failed: {exc}\n{traceback.format_exc()}")

            for w in caught:
                report["warnings"].append(f"{w.category.__name__}: {w.message}")

    except Exception as exc:
        report["errors"].append(f"audit fatal error: {exc}\n{traceback.format_exc()}")
    finally:
        _write_report(args.output, report)
        print(
            "[audit_blender_roundtrip] "
            f"blender={report['blender_version']} "
            f"niftools={report['niftools_present']} ({report['niftools_version']}) "
            f"import_ok={report['import_ok']} export_ok={report['export_ok']} "
            f"meshes={report['mesh_count']} verts={report['vertex_count']} "
            f"errors={len(report['errors'])} warnings={len(report['warnings'])}"
        )


if __name__ == "__main__":
    main()
