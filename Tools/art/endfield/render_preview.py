# -*- coding: utf-8 -*-
"""S41b：渲染 LOD0 GLB 预览（1024²，3/4 视角，三点光，灰色底）。

blender.exe --background --factory-startup --python render_preview.py -- --glb <path> --png <path> [--samples 64]
"""
import math
import os
import sys

import bpy
from mathutils import Vector


def parse():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    o = {"glb": None, "png": None, "samples": 64}
    i = 0
    while i < len(argv):
        k = argv[i]
        if k == "--glb":
            o["glb"] = argv[i + 1]; i += 2
        elif k == "--png":
            o["png"] = argv[i + 1]; i += 2
        elif k == "--samples":
            o["samples"] = int(argv[i + 1]); i += 2
        else:
            i += 1
    return o


def main():
    o = parse()
    for ob in list(bpy.data.objects):
        bpy.data.objects.remove(ob, do_unlink=True)
    bpy.ops.import_scene.gltf(filepath=o["glb"])
    meshes = [ob for ob in bpy.data.objects if ob.type == "MESH"]
    lo = Vector((1e9, 1e9, 1e9))
    hi = Vector((-1e9, -1e9, -1e9))
    for ob in meshes:
        for c in ob.bound_box:
            w = ob.matrix_world @ Vector(c)
            lo = Vector((min(lo.x, w.x), min(lo.y, w.y), min(lo.z, w.z)))
            hi = Vector((max(hi.x, w.x), max(hi.y, w.y), max(hi.z, w.z)))
    center = (lo + hi) / 2.0
    center.z = (hi.z) / 2.0
    size = max(hi.x - lo.x, hi.y - lo.y, hi.z - lo.z)

    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = o["samples"]
    scene.cycles.use_denoising = True
    try:
        scene.cycles.denoiser = "OPENIMAGEDENOISE"
    except TypeError:
        pass
    scene.render.resolution_x = 1024
    scene.render.resolution_y = 1024
    scene.render.resolution_percentage = 100
    scene.render.image_settings.file_format = "PNG"
    scene.render.film_transparent = False
    scene.view_settings.view_transform = "AgX"
    scene.view_settings.look = "None"

    # 灰色底：世界色 + 地面
    world = bpy.data.worlds.new("grey")
    world.use_nodes = True
    bg = world.node_tree.nodes["Background"]
    bg.inputs[0].default_value = (0.42, 0.42, 0.42, 1.0)
    bg.inputs[1].default_value = 1.0
    scene.world = world

    bpy.ops.mesh.primitive_plane_add(size=max(6.0, size * 3.5), location=(center.x, center.y, 0))
    ground = bpy.context.active_object
    gm = bpy.data.materials.new("ground")
    gm.use_nodes = True
    gm.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.22, 0.22, 0.22, 1)
    gm.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.9
    ground.data.materials.append(gm)

    def area(name, loc, energy, size_, look_at):
        ld = bpy.data.lights.new(name, "AREA")
        ld.energy = energy
        ld.size = size_
        ob = bpy.data.objects.new(name, ld)
        bpy.context.scene.collection.objects.link(ob)
        ob.location = loc
        d = (Vector(look_at) - Vector(loc))
        ob.rotation_euler = d.to_track_quat("-Z", "Y").to_euler()
        return ob

    k = size * 0.9
    area("key", center + Vector((k * 1.2, -k * 1.4, k * 1.8)), 1100 * max(1.0, size), size * 1.2, center)
    area("fill", center + Vector((-k * 1.6, -k * 0.6, k * 0.9)), 320 * max(1.0, size), size * 1.6, center)
    area("rim", center + Vector((-k * 0.4, k * 1.8, k * 1.6)), 600 * max(1.0, size), size * 0.8, center)

    dist = size * 1.85 + 1.2
    cam_loc = center + Vector((dist * 0.75, -dist * 0.82, dist * 0.55))
    cam_data = bpy.data.cameras.new("cam")
    cam_data.lens = 45
    cam = bpy.data.objects.new("cam", cam_data)
    bpy.context.scene.collection.objects.link(cam)
    cam.location = cam_loc
    d = center - cam_loc
    cam.rotation_euler = d.to_track_quat("-Z", "Y").to_euler()
    scene.camera = cam

    os.makedirs(os.path.dirname(o["png"]), exist_ok=True)
    scene.render.filepath = o["png"]
    bpy.ops.render.render(write_still=True)
    print("HEADLESS_RENDER", o["png"], os.path.getsize(o["png"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
