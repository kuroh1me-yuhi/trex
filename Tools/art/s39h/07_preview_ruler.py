"""S39h step 7: orthographic front + side previews with a 1.70 m height ruler.

Imports the exported char_mid_arms_down.glb (so the preview checks the real
deliverable), adds a 0.1 m tick ruler beside the figure, renders orthographic
front (+X looking -X) and side (+Y looking -Y) at 1024x1024 on flat grey.
"""

import os

import bpy
from mathutils import Vector

GLB = r"E:\gameset\Art\TripoAssets\S39\final\char_mid_arms_down.glb"
RENDERS = r"E:\gameset\Art\TripoAssets\S39\final\renders"


def log(message):
    print("[S39H-07] " + message, flush=True)


def main():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=GLB)
    scene = bpy.context.scene
    scene.render.engine = "BLENDER_WORKBENCH"
    scene.render.resolution_x = 1024
    scene.render.resolution_y = 1024
    scene.render.image_settings.file_format = "PNG"
    scene.display.shading.light = "FLAT"
    scene.display.shading.color_type = "SINGLE"
    scene.display.shading.single_color = (0.55, 0.56, 0.58)
    scene.display.shading.background_type = "VIEWPORT"
    scene.display.shading.background_color = (0.85, 0.86, 0.88)
    scene.render.film_transparent = False

    # ruler: tick every 0.1 m, a long bar at 0 / 0.5 / 1.0 / 1.5 / 1.7 m
    mat = bpy.data.materials.new("Ruler")
    mat.diffuse_color = (0.1, 0.1, 0.1, 1.0)
    for i in range(18):
        z = i * 0.1
        if z > 1.7 + 1e-6:
            break
        length = 0.12 if abs(z - round(z * 2) / 2) < 1e-6 else 0.05
        bpy.ops.mesh.primitive_cube_add(size=1.0, location=(-0.75, -0.9, z + 0.005))
        tick = bpy.context.active_object
        tick.scale = (length, 0.008, 0.008)
        tick.data.materials.append(mat)
    bpy.ops.mesh.primitive_cube_add(size=1.0, location=(-0.75, -0.9, 0.85))
    rail = bpy.context.active_object
    rail.scale = (0.006, 0.006, 1.7)
    rail.data.materials.append(mat)

    cam_data = bpy.data.cameras.new("PreviewCam")
    cam_data.type = "ORTHO"
    cam_data.ortho_scale = 2.4
    cam = bpy.data.objects.new("PreviewCam", cam_data)
    scene.collection.objects.link(cam)
    scene.camera = cam
    target = Vector((0.0, 0.0, 0.85))
    for name, loc in (("front", (5.0, 0.0, 0.85)), ("side", (0.0, -5.0, 0.85))):
        cam.location = loc
        cam.rotation_euler = (target - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
        out = os.path.join(RENDERS, "mid_ortho_%s_ruler.png" % name)
        scene.render.filepath = out
        bpy.ops.render.render(write_still=True)
        log("rendered " + out)
    log("DONE")


main()
