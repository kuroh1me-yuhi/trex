# -*- coding: utf-8 -*-
"""Render the final stills (hero + rear) and export a GLB of the model collection."""
import bpy
import sys

WK = "E:/gameset"
BLEND = WK + "/models/reactor_v001.blend"
argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
MODE = argv[0] if argv else "render"

sc = bpy.context.scene
sc.render.image_settings.file_format = "PNG"

if MODE == "render":
    jobs = [("CAM-Hero", WK + "/renders/reactor_hero.png", 1200, 1500, 140),
            ("CAM-Back", WK + "/renders/reactor_rear.png", 960, 1200, 96)]
    for cam_name, path, w, h, smp in jobs:
        cam = bpy.data.objects.get(cam_name)
        if cam is None:
            print("[SKIP] missing camera", cam_name)
            continue
        sc.camera = cam
        sc.render.resolution_x = w
        sc.render.resolution_y = h
        sc.cycles.samples = smp
        sc.render.filepath = path
        bpy.ops.render.render(write_still=True)
        print("[RENDER]", cam_name, "->", path)

elif MODE == "glb":
    out = WK + "/exports/reactor_v001.glb"
    bpy.ops.object.select_all(action="DESELECT")
    coll = bpy.data.collections.get("COL-Reactor")
    n = 0
    for ob in coll.all_objects:
        if ob.type in {"MESH", "EMPTY"}:
            ob.select_set(True)
            n += 1
    root = coll.all_objects[0] if n else None
    bpy.context.view_layer.objects.active = next(
        (o for o in coll.all_objects if o.name == "GEO-Reactor_Root"), root)
    bpy.ops.export_scene.gltf(
        filepath=out,
        export_format="GLB",
        use_selection=True,
        export_apply=True,
        export_yup=True,
        export_materials="EXPORT",
        export_cameras=False,
        export_lights=False,
    )
    print("[GLB]", out, "objects=%d" % n)
