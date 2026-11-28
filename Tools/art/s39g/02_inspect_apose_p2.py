"""S39g step 2: inspect the T-pose high-poly (char_apose_p2) as the Plan B geometry source.

Renders four orthographic views and reports per-axis extents so the pose and the
facing axis are established numerically rather than guessed from thumbnails.
"""

import json
import os

import bpy
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\apose\char_apose_p2.decoded-96daa02ac7c8.glb"
OUT = r"E:\gameset\Art\TripoAssets\S39\final"
RENDERS = os.path.join(OUT, "renders")


def log(message):
    print("[S39G-02] " + message, flush=True)


def world_bounds(meshes):
    lo = Vector((1e9, 1e9, 1e9))
    hi = Vector((-1e9, -1e9, -1e9))
    for obj in meshes:
        mw = obj.matrix_world
        for v in obj.data.vertices:
            p = mw @ v.co
            for i in range(3):
                lo[i] = min(lo[i], p[i])
                hi[i] = max(hi[i], p[i])
    return lo, hi


def main():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=SRC)
    meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    stats = []
    for obj in meshes:
        me = obj.data
        me.calc_loop_triangles()
        images = []
        for slot in obj.material_slots:
            if slot.material and slot.material.use_nodes:
                for node in slot.material.node_tree.nodes:
                    if node.type == "TEX_IMAGE" and node.image:
                        images.append(
                            {
                                "name": node.image.name,
                                "size": list(node.image.size),
                                "packed": bool(node.image.packed_file),
                            }
                        )
        stats.append(
            {
                "object": obj.name,
                "triangles": len(me.loop_triangles),
                "vertices": len(me.vertices),
                "images": images,
            }
        )
    lo, hi = world_bounds(meshes)
    log("meshes %d stats %s" % (len(meshes), json.dumps(stats)[:1500]))
    log("bounds lo=%s hi=%s size=%s" % (
        tuple(round(v, 4) for v in lo),
        tuple(round(v, 4) for v in hi),
        tuple(round(hi[i] - lo[i], 4) for i in range(3)),
    ))

    # Facing probe: boot cluster is rigid and unambiguous.  The toe sticks out
    # further from the ankle than the heel does, along the facing axis.
    pts = []
    for obj in meshes:
        mw = obj.matrix_world
        pts.extend([mw @ v.co for v in obj.data.vertices])
    height = hi.z - lo.z
    boot = [p for p in pts if p.z < lo.z + 0.06 * height]
    probe = {}
    for axis, name in ((0, "x"), (1, "y")):
        vals = [p[axis] for p in boot]
        centre = sum(vals) / len(vals)
        probe[name] = {
            "min": round(min(vals), 4),
            "max": round(max(vals), 4),
            "centre": round(centre, 4),
            "toe_side": "+" if (max(vals) - centre) > (centre - min(vals)) else "-",
        }
    log("boot facing probe " + json.dumps(probe))

    scene = bpy.context.scene
    scene.render.engine = "BLENDER_EEVEE_NEXT"
    scene.render.resolution_x = 900
    scene.render.resolution_y = 1200
    scene.render.image_settings.file_format = "PNG"
    scene.view_settings.look = "AgX - Medium High Contrast"
    scene.eevee.taa_render_samples = 32
    world = bpy.data.worlds.new("W")
    world.use_nodes = True
    bg = world.node_tree.nodes["Background"]
    bg.inputs["Color"].default_value = (0.85, 0.86, 0.88, 1.0)
    bg.inputs["Strength"].default_value = 0.9
    scene.world = world
    centre = (lo + hi) * 0.5
    size = max(hi[i] - lo[i] for i in range(3))
    for name, loc, energy, sz in (
        ("Key", (centre.x - 2.6, centre.y - 3.8, centre.z + 2.0), 900.0, 3.2),
        ("Fill", (centre.x + 3.0, centre.y - 2.2, centre.z + 0.6), 480.0, 3.0),
        ("Rim", (centre.x, centre.y + 3.0, centre.z + 1.8), 800.0, 2.5),
    ):
        d = bpy.data.lights.new(name, "AREA")
        d.energy = energy
        d.shape = "DISK"
        d.size = sz
        lamp = bpy.data.objects.new(name, d)
        scene.collection.objects.link(lamp)
        lamp.location = loc
        lamp.rotation_euler = (centre - lamp.location).to_track_quat("-Z", "Y").to_euler()
    cam_data = bpy.data.cameras.new("Cam")
    cam_data.type = "ORTHO"
    cam_data.ortho_scale = size * 1.08
    cam = bpy.data.objects.new("Cam", cam_data)
    scene.collection.objects.link(cam)
    scene.camera = cam
    paths = {}
    for name, offset in (
        ("front", (0.0, -1.0, 0.0)),
        ("left", (-1.0, 0.0, 0.0)),
        ("back", (0.0, 1.0, 0.0)),
        ("right", (1.0, 0.0, 0.0)),
    ):
        cam.location = centre + Vector(offset) * size * 2.5
        cam.rotation_euler = (centre - cam.location).to_track_quat("-Z", "Y").to_euler()
        out = os.path.join(RENDERS, "apose_p2_%s.png" % name)
        scene.render.filepath = out
        bpy.ops.render.render(write_still=True)
        paths[name] = out
        log("rendered " + out)

    payload = {
        "source": SRC,
        "meshes": stats,
        "bounds": {"lo": [round(v, 5) for v in lo], "hi": [round(v, 5) for v in hi]},
        "size": [round(hi[i] - lo[i], 5) for i in range(3)],
        "boot_probe": probe,
        "renders": paths,
    }
    with open(os.path.join(OUT, "apose-p2-inspect.json"), "w", encoding="utf-8") as fh:
        json.dump(payload, fh, ensure_ascii=False, indent=2)
    log("DONE")


main()
