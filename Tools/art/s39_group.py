"""Probe: use separate_by_collision's pure-python backend in background mode."""
import sys, json, time
from pathlib import Path

import bpy

sys.path.insert(0, str(Path(r"C:\Users\user\AppData\Roaming\Blender Foundation\Blender\4.5\extensions\blender_org\separate_by_collision")))
import py_collisions

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = Path(r"E:\gameset\Art\TripoAssets\S39\strip")
OUT.mkdir(parents=True, exist_ok=True)

# clean scene
for ob in list(bpy.data.objects):
    bpy.data.objects.remove(ob, do_unlink=True)

bpy.ops.import_scene.gltf(filepath=SRC)
meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
print("MESHES", [o.name for o in meshes])
ob = max(meshes, key=lambda o: len(o.data.vertices))
me = ob.data
me.calc_loop_triangles()
print("VERTS", len(me.vertices), "TRIS", len(me.loop_triangles))

report = {}
for radius in (0.0005, 0.002, 0.005, 0.01, 0.02, 0.04):
    t0 = time.time()
    try:
        groups = py_collisions.calculate_collisions(me, radius, "SURFACE")
    except Exception as exc:  # noqa: BLE001
        print("FAIL", radius, type(exc).__name__, exc)
        report[str(radius)] = {"error": f"{type(exc).__name__}: {exc}"}
        continue
    sizes = sorted((sum(len(i.face_indices()) if hasattr(i, "face_indices") else 0 for i in grp) for grp in groups.values()), reverse=True)
    report[str(radius)] = {
        "groups": len(groups),
        "secs": round(time.time() - t0, 2),
        "top": sizes[:12],
    }
    print("RADIUS", radius, "GROUPS", len(groups), "secs", round(time.time() - t0, 2), "top", sizes[:12])

(OUT / "collision_groups.json").write_text(json.dumps(report, ensure_ascii=False, indent=1), encoding="utf-8")
print("DONE")
