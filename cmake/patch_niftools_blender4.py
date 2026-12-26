#!/usr/bin/env python3
"""Patch io_scene_niftools v0.1.1 for Blender 4.0-4.2+ API compatibility.

Blender 4.0 removed Object.face_maps / bmesh face_map layers and Blender 4.1
removed Mesh.use_auto_smooth and Mesh.calc_normals_split(). This patcher swaps
those calls for guarded equivalents backed by Blender 4.x FACE attributes so
bundled (and standalone) NifTools v0.1.1 imports and exports cleanly on Blender
4.2 LTS while remaining backwards-compatible with Blender 2.93-3.6.

Usage:
    python patch_niftools_blender4.py <path/to/io_scene_niftools>
"""

import os
import sys


def _replace_once(text, old, new, label):
    if new in text:
        return text, False
    if old not in text:
        raise RuntimeError(f"Expected snippet not found while patching {label}")
    return text.replace(old, new, 1), True


def patch_addon(addon_dir):
    changed = 0

    # 1. modules/nif_import/geometry/vertex/__init__.py
    vertex_init = os.path.join(addon_dir, "modules", "nif_import", "geometry", "vertex", "__init__.py")
    if os.path.isfile(vertex_init):
        with open(vertex_init, "r", encoding="utf-8") as f:
            src = f.read()
        src, did = _replace_once(
            src,
            "            b_mesh.use_auto_smooth = True",
            "            if hasattr(b_mesh, 'use_auto_smooth'):\n                b_mesh.use_auto_smooth = True",
            vertex_init,
        )
        if did:
            with open(vertex_init, "w", encoding="utf-8", newline="\n") as f:
                f.write(src)
            changed += 1

    # 2. modules/nif_import/geometry/vertex/groups.py
    groups_py = os.path.join(addon_dir, "modules", "nif_import", "geometry", "vertex", "groups.py")
    if os.path.isfile(groups_py):
        with open(groups_py, "r", encoding="utf-8") as f:
            src = f.read()
        old_set_face_maps = """        for group_name, tri_indices in face_maps.items():
            if group_name not in b_obj.face_maps:
                f_group = b_obj.face_maps.new(name=group_name)
            else:
                f_group = b_obj.face_maps[group_name]
            f_group.add(tri_indices)"""
        new_set_face_maps = """        if hasattr(b_obj, 'face_maps'):
            for group_name, tri_indices in face_maps.items():
                if group_name not in b_obj.face_maps:
                    f_group = b_obj.face_maps.new(name=group_name)
                else:
                    f_group = b_obj.face_maps[group_name]
                f_group.add(tri_indices)
            return

        b_mesh = getattr(b_obj, 'data', None)
        if not b_mesh or not hasattr(b_mesh, 'attributes'):
            return
        n_polys = len(b_mesh.polygons)
        for group_name, tri_indices in face_maps.items():
            attr = b_mesh.attributes.get(group_name)
            if attr is None or attr.domain != 'FACE' or attr.data_type != 'BOOLEAN':
                if attr is not None:
                    b_mesh.attributes.remove(attr)
                attr = b_mesh.attributes.new(name=group_name, type='BOOLEAN', domain='FACE')
            values = [False] * n_polys
            for idx in tri_indices:
                if 0 <= idx < n_polys:
                    values[idx] = True
            if n_polys:
                attr.data.foreach_set('value', values)"""
        src, did = _replace_once(src, old_set_face_maps, new_set_face_maps, groups_py)
        if did:
            with open(groups_py, "w", encoding="utf-8", newline="\n") as f:
                f.write(src)
            changed += 1

    # 3. modules/nif_export/geometry/mesh/__init__.py
    mesh_export = os.path.join(addon_dir, "modules", "nif_export", "geometry", "mesh", "__init__.py")
    if os.path.isfile(mesh_export):
        with open(mesh_export, "r", encoding="utf-8") as f:
            src = f.read()

        src, did1 = _replace_once(
            src,
            "            b_mesh.calc_normals_split()\n"
            "            loop_normals = np.zeros((n_loops, 3), dtype=float)\n"
            "            b_mesh.loops.foreach_get('normal', loop_normals.reshape((-1, 1)))",
            "            if hasattr(b_mesh, 'calc_normals_split'):\n"
            "                b_mesh.calc_normals_split()\n"
            "            loop_normals = np.zeros((n_loops, 3), dtype=float)\n"
            "            if hasattr(b_mesh, 'corner_normals') and not hasattr(b_mesh.loops[0], 'normal') if n_loops else False:\n"
            "                b_mesh.corner_normals.foreach_get('vector', loop_normals.reshape((-1, 1)))\n"
            "            else:\n"
            "                b_mesh.loops.foreach_get('normal', loop_normals.reshape((-1, 1)))",
            mesh_export + " (calc_normals_split)",
        )

        old_part_order = """            part_order = [NifClasses.BSDismemberBodyPartType[face_map.name] for face_map in
                          b_obj.face_maps if face_map.name in NifClasses.BSDismemberBodyPartType.__members__]"""
        new_part_order = """            if hasattr(b_obj, 'face_maps'):
                part_order = [NifClasses.BSDismemberBodyPartType[face_map.name] for face_map in
                              b_obj.face_maps if face_map.name in NifClasses.BSDismemberBodyPartType.__members__]
            else:
                part_order = [NifClasses.BSDismemberBodyPartType[attr.name] for attr in
                              b_obj.data.attributes if attr.domain == 'FACE' and attr.name in NifClasses.BSDismemberBodyPartType.__members__]"""
        src, did2 = _replace_once(src, old_part_order, new_part_order, mesh_export + " (part_order)")

        old_get_poly_parts = """        index_group_map = {-1: -1}
        for bodypartgroupname in [member.name for member in NifClasses.BSDismemberBodyPartType]:
            face_map = b_obj.face_maps.get(bodypartgroupname)
            if face_map:
                index_group_map[face_map.index] = NifClasses.BSDismemberBodyPartType[bodypartgroupname]
        if len(index_group_map) <= 1:
            # there were no valid face maps
            return np.array([])
        bm = bmesh.new()
        bm.from_mesh(b_mesh)
        bm.faces.ensure_lookup_table()
        fm = bm.faces.layers.face_map.verify()
        polygon_parts = np.array([index_group_map.get(face[fm], -1) for face in bm.faces], dtype=int)
        bm.free()
        return polygon_parts"""
        new_get_poly_parts = """        if not hasattr(b_obj, 'face_maps'):
            n_polys = len(b_mesh.polygons)
            if n_polys == 0 or not hasattr(b_mesh, 'attributes'):
                return np.array([])
            polygon_parts = np.full(n_polys, -1, dtype=int)
            found = False
            for bodypartgroupname in [member.name for member in NifClasses.BSDismemberBodyPartType]:
                attr = b_mesh.attributes.get(bodypartgroupname)
                if attr and attr.domain == 'FACE' and attr.data_type == 'BOOLEAN':
                    found = True
                    vals = np.zeros(n_polys, dtype=bool)
                    attr.data.foreach_get('value', vals)
                    polygon_parts[vals] = NifClasses.BSDismemberBodyPartType[bodypartgroupname]
            return polygon_parts if found else np.array([])

        index_group_map = {-1: -1}
        for bodypartgroupname in [member.name for member in NifClasses.BSDismemberBodyPartType]:
            face_map = b_obj.face_maps.get(bodypartgroupname)
            if face_map:
                index_group_map[face_map.index] = NifClasses.BSDismemberBodyPartType[bodypartgroupname]
        if len(index_group_map) <= 1:
            # there were no valid face maps
            return np.array([])
        bm = bmesh.new()
        bm.from_mesh(b_mesh)
        bm.faces.ensure_lookup_table()
        fm = bm.faces.layers.face_map.verify()
        polygon_parts = np.array([index_group_map.get(face[fm], -1) for face in bm.faces], dtype=int)
        bm.free()
        return polygon_parts"""
        src, did3 = _replace_once(src, old_get_poly_parts, new_get_poly_parts, mesh_export + " (get_polygon_parts)")

        if did1 or did2 or did3:
            with open(mesh_export, "w", encoding="utf-8", newline="\n") as f:
                f.write(src)
            changed += 1

    # 4. modules/nif_import/collision/__init__.py
    # Blender 4.0 removed the positional context-override dict for bpy.ops
    # (ValueError: 1-2 args execution context is supported). Use
    # bpy.context.temp_override() when available so collision shapes
    # (bhkBoxShape etc.) import on Blender 4.x.
    collision_init = os.path.join(addon_dir, "modules", "nif_import", "collision", "__init__.py")
    if os.path.isfile(collision_init):
        with open(collision_init, "r", encoding="utf-8", newline="") as f:
            src = f.read()
        eol = "\r\n" if "\r\n" in src else "\n"
        src = src.replace("\r\n", "\n")
        old_override = (
            "        override = bpy.context.copy()\n"
            "        override['selected_objects'] = b_obj\n"
            "        bpy.ops.rigidbody.object_add(override)\n"
        )
        new_override = (
            "        if hasattr(bpy.context, 'temp_override'):\n"
            "            with bpy.context.temp_override(active_object=b_obj, object=b_obj, selected_objects=[b_obj]):\n"
            "                bpy.ops.rigidbody.object_add()\n"
            "        else:\n"
            "            override = bpy.context.copy()\n"
            "            override['selected_objects'] = b_obj\n"
            "            bpy.ops.rigidbody.object_add(override)\n"
        )
        src, did = _replace_once(src, old_override, new_override, collision_init)
        if did:
            with open(collision_init, "w", encoding="utf-8", newline="") as f:
                f.write(src.replace("\n", eol))
            changed += 1

    return changed


def main():
    if len(sys.argv) != 2:
        print("Usage: patch_niftools_blender4.py <addon_dir>", file=sys.stderr)
        return 2
    addon_dir = sys.argv[1]
    if not os.path.isdir(addon_dir):
        print(f"Missing addon directory: {addon_dir}", file=sys.stderr)
        return 1
    changed = patch_addon(addon_dir)
    print(f"patch_niftools_blender4: {changed} file(s) updated in {addon_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
