"""E5 prep: decimate the 41 scan FBX sources to a renderable budget before Unreal sees them.

Why this exists (measured, not assumed): importing the raw sources produced 1 000 000 tris and
a 68 MB .uasset per prop in the unit run (3 props = 278 MB). 41 props that way is ~3.7 GB against
a 2 GB import budget, and ~12 000 instances of a 1M-tri mesh cannot be drawn in 16.6 ms at 1080p
inside the HISM scatter. So the geometry is reduced to TARGET_TRIS with a Blender collapse
decimation, which keeps the UVs (the 2K texture detail is what the closeup has to show) and the
silhouette.

Run (script mode, no GUI, no user add-ons, factory startup):
  "E:/Tools/blender/blender.exe" -b --factory-startup \
      -P Tools/art/_e5_decimate.py -- --jobs build/e5/decimate_jobs.json --index 0 --count 1
Job list is produced by Tools/art/import_env_e5.py (prepare pass) or by --make-jobs.

Output: ArtStaging/S52_Props_LOD/<short>.fbx  (same units as the source; the scatter normalises
the final size from the vendor's physicalSize, so a unit drift cannot change the world scale).
"""
import json
import os
import sys

import bpy

TARGET_TRIS = 30000


def parse_args():
    argv = sys.argv
    argv = argv[argv.index("--") + 1:] if "--" in argv else []
    out = {"jobs": "", "index": 0, "count": 1, "target": TARGET_TRIS}
    index = 0
    while index < len(argv):
        key = argv[index].lstrip("-")
        value = argv[index + 1] if index + 1 < len(argv) else ""
        if key in out:
            out[key] = value if key == "jobs" else int(value)
            index += 2
        else:
            index += 1
    out["index"] = int(out["index"])
    out["count"] = int(out["count"])
    out["target"] = int(out["target"])
    return out


def reset_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def imported_meshes():
    return [obj for obj in bpy.context.scene.objects if obj.type == "MESH"]


def triangle_count():
    total = 0
    for obj in imported_meshes():
        mesh = obj.data
        mesh.calc_loop_triangles()
        total += len(mesh.loop_triangles)
    return total


def decimate(target):
    """Collapse-decimate every mesh object to `target` triangles in total."""
    before = triangle_count()
    if before <= 0:
        return 0, 0
    if before <= target:
        return before, before
    ratio = float(target) / float(before)
    for obj in imported_meshes():
        bpy.context.view_layer.objects.active = obj
        obj.select_set(True)
        modifier = obj.modifiers.new(name="E5Decimate", type="DECIMATE")
        modifier.decimate_type = "COLLAPSE"
        modifier.ratio = ratio
        modifier.use_collapse_triangulate = True
        bpy.ops.object.modifier_apply(modifier=modifier.name)
        obj.select_set(False)
    return before, triangle_count()


def main():
    args = parse_args()
    jobs = json.load(open(args["jobs"], encoding="utf-8"))
    subset = jobs[args["index"]: args["index"] + args["count"]]
    results = []
    for job in subset:
        reset_scene()
        record = {"short": job["short"], "source": job["fbx"], "target": job["target_tris"]}
        try:
            bpy.ops.import_scene.fbx(filepath=job["fbx"], use_custom_normals=True)
            before, after = decimate(int(job["target_tris"]))
            os.makedirs(os.path.dirname(job["out"]), exist_ok=True)
            bpy.ops.export_scene.fbx(
                filepath=job["out"],
                use_selection=False,
                object_types={"MESH"},
                mesh_smooth_type="FACE",
                use_mesh_modifiers=True,
                bake_anim=False,
                embed_textures=False,
                path_mode="AUTO",
                apply_scale_options="FBX_SCALE_NONE",
                apply_unit_scale=True,
                use_space_transform=True,
                axis_up="Z",
                axis_forward="-Y",
            )
            record.update({"tris_before": before, "tris_after": after,
                           "out": job["out"],
                           "out_bytes": os.path.getsize(job["out"]) if os.path.isfile(job["out"]) else 0,
                           "status": "ok"})
        except Exception as exc:                        # noqa: BLE001 - one bad asset must not stop the batch
            record.update({"status": "failed", "reason": "%s: %s" % (type(exc).__name__, exc)})
        results.append(record)
        print("E5DECIMATE %s" % json.dumps(record))
    print("E5DECIMATE_DONE %s" % json.dumps({"jobs": len(results)}))


main()
