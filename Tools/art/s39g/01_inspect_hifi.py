"""S39g step 1: inspect the image-version high-poly and render orthographic views.

Establishes the actual world-space bounds, triangle count, material/texture state
and the visible pose so Gate 1 targets are measured, not guessed.
"""

import json
import math
import os
import sys

import bpy
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\hifi\char_hifi_raw.decoded-ca3b5976d85c.glb"
OUT = r"E:\gameset\Art\TripoAssets\S39\final"
RENDERS = os.path.join(OUT, "renders")


def log(message):
    print("[S39G-01] " + message, flush=True)


def clear():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def import_glb(path):
    bpy.ops.import_scene.gltf(filepath=path)
    meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    return meshes


def describe(meshes):
    stats = []
    for obj in meshes:
        me = obj.data
        me.calc_loop_triangles()
        uv_layers = [layer.name for layer in me.uv_layers]
        mats = []
        for slot in obj.material_slots:
            if slot.material is None:
                continue
            images = []
            if slot.material.use_nodes:
                for node in slot.material.node_tree.nodes:
                    if node.type == "TEX_IMAGE" and node.image is not None:
                        images.append(
                            {
                                "name": node.image.name,
                                "size": list(node.image.size),
                                "packed": bool(node.image.packed_file),
                                "source": node.image.source,
                            }
                        )
            mats.append({"name": slot.material.name, "images": images})
        stats.append(
            {
                "object": obj.name,
                "triangles": len(me.loop_triangles),
                "vertices": len(me.vertices),
                "uv_layers": uv_layers,
                "materials": mats,
                "matrix_world": [round(v, 6) for row in obj.matrix_world for v in row],
            }
        )
    return stats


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


def setup_render(meshes, tag):
    scene = bpy.context.scene
    scene.render.engine = "BLENDER_EEVEE_NEXT"
    scene.render.resolution_x = 900
    scene.render.resolution_y = 1200
    scene.render.image_settings.file_format = "PNG"
    scene.view_settings.look = "AgX - Medium High Contrast"
    scene.eevee.taa_render_samples = 32

    world = bpy.data.worlds.new("S39GWorld")
    world.use_nodes = True
    bg = world.node_tree.nodes["Background"]
    bg.inputs["Color"].default_value = (0.85, 0.86, 0.88, 1.0)
    bg.inputs["Strength"].default_value = 0.9
    scene.world = world

    lo, hi = world_bounds(meshes)
    centre = (lo + hi) * 0.5
    size = max(hi.x - lo.x, hi.y - lo.y, hi.z - lo.z)
    for name, location, energy, sz in (
        ("Key", (centre.x - 2.6, centre.y - 3.8, centre.z + 2.0), 900.0, 3.2),
        ("Fill", (centre.x + 3.0, centre.y - 2.2, centre.z + 0.6), 480.0, 3.0),
        ("Rim", (centre.x, centre.y + 3.0, centre.z + 1.8), 800.0, 2.5),
    ):
        data = bpy.data.lights.new(name, "AREA")
        data.energy = energy
        data.shape = "DISK"
        data.size = sz
        light = bpy.data.objects.new(name, data)
        scene.collection.objects.link(light)
        light.location = location
        light.rotation_euler = (centre - light.location).to_track_quat("-Z", "Y").to_euler()

    cam_data = bpy.data.cameras.new("Cam")
    cam_data.type = "ORTHO"
    cam_data.ortho_scale = size * 1.08
    cam = bpy.data.objects.new("Cam", cam_data)
    scene.collection.objects.link(cam)
    scene.camera = cam
    return scene, cam, centre, size


def shoot(scene, cam, centre, size, views, tag):
    paths = {}
    dist = size * 2.5
    for name, offset in views.items():
        cam.location = centre + Vector(offset) * dist
        cam.rotation_euler = (centre - cam.location).to_track_quat("-Z", "Y").to_euler()
        out = os.path.join(RENDERS, "hifi_%s_%s.png" % (tag, name))
        scene.render.filepath = out
        bpy.ops.render.render(write_still=True)
        paths[name] = out
        log("rendered " + out)
    return paths


def main():
    clear()
    meshes = import_glb(SRC)
    stats = describe(meshes)
    lo, hi = world_bounds(meshes)
    log("meshes: %d" % len(meshes))
    log("stats: " + json.dumps(stats, ensure_ascii=False)[:4000])
    log("bounds lo=%s hi=%s" % (tuple(round(v, 4) for v in lo), tuple(round(v, 4) for v in hi)))
    log("size=%s" % (tuple(round(hi[i] - lo[i], 4) for i in range(3)),))

    scene, cam, centre, size = setup_render(meshes, "raw")
    views = {
        "front": (0.0, -1.0, 0.0),
        "left": (-1.0, 0.0, 0.0),
        "back": (0.0, 1.0, 0.0),
        "right": (1.0, 0.0, 0.0),
    }
    paths = shoot(scene, cam, centre, size, views, "raw")

    payload = {
        "source": SRC,
        "meshes": stats,
        "bounds": {"lo": [round(v, 5) for v in lo], "hi": [round(v, 5) for v in hi]},
        "size": [round(hi[i] - lo[i], 5) for i in range(3)],
        "renders": paths,
    }
    with open(os.path.join(OUT, "hifi-inspect.json"), "w", encoding="utf-8") as fh:
        json.dump(payload, fh, ensure_ascii=False, indent=2)
    log("DONE")


main()
