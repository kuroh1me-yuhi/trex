"""S39h step 5: write the posed vertices back into the work blend and render 4 views.

Reads hifi_m.blend (step 1, CHAR_HiFi with scale applied) and
hifi_posed_verts.npy (step 4).  Saves hifi_posed.blend and renders
posed_{front,left,right,back}.png plus a shoulder close-up.
"""

import os

import bpy
import numpy as np
from mathutils import Vector

WORK = r"E:\gameset\Art\TripoAssets\S39\final\work"
RENDERS = r"E:\gameset\Art\TripoAssets\S39\final\renders"
WORK_BLEND = os.path.join(WORK, "hifi_m.blend")
POSED_BLEND = os.path.join(WORK, "hifi_posed.blend")


def log(message):
    print("[S39H-05] " + message, flush=True)


def setup(scene):
    scene.render.engine = "BLENDER_EEVEE_NEXT"
    scene.render.resolution_x = 900
    scene.render.resolution_y = 1200
    scene.render.image_settings.file_format = "PNG"
    scene.view_settings.look = "AgX - Medium High Contrast"
    world = bpy.data.worlds.new("S39HPosedWorld")
    world.use_nodes = True
    bg = world.node_tree.nodes["Background"]
    bg.inputs["Color"].default_value = (0.85, 0.86, 0.88, 1.0)
    bg.inputs["Strength"].default_value = 0.9
    scene.world = world
    for name, loc, energy in (("Key", (4.0, -3.0, 3.0), 900.0), ("Fill", (-3.0, 3.0, 1.5), 480.0)):
        data = bpy.data.lights.new(name, "AREA")
        data.energy = energy
        data.size = 3.0
        light = bpy.data.objects.new(name, data)
        scene.collection.objects.link(light)
        light.location = loc
        light.rotation_euler = (Vector((0, 0, 0.9)) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
    cam_data = bpy.data.cameras.new("PosedCam")
    cam_data.type = "ORTHO"
    cam_data.ortho_scale = 2.2
    cam = bpy.data.objects.new("PosedCam", cam_data)
    scene.collection.objects.link(cam)
    scene.camera = cam
    return cam


def shoot(scene, cam, name, location, target=(0.0, 0.0, 0.88), ortho_scale=2.2):
    cam.data.ortho_scale = ortho_scale
    cam.location = location
    cam.rotation_euler = (Vector(target) - Vector(location)).to_track_quat("-Z", "Y").to_euler()
    out = os.path.join(RENDERS, "posed_%s.png" % name)
    scene.render.filepath = out
    bpy.ops.render.render(write_still=True)
    log("rendered " + out)


def main():
    bpy.ops.wm.open_mainfile(filepath=WORK_BLEND)
    obj = bpy.data.objects["CHAR_HiFi"]
    me = obj.data
    posed = np.load(os.path.join(WORK, "hifi_posed_verts.npy")).astype(np.float32)
    assert len(posed) == len(me.vertices), "vertex count mismatch"
    me.vertices.foreach_set("co", posed.reshape(-1))
    me.update()
    bpy.ops.wm.save_as_mainfile(filepath=POSED_BLEND)
    log("saved " + POSED_BLEND)

    scene = bpy.context.scene
    cam = setup(scene)
    shoot(scene, cam, "front_posX", (4.5, 0.0, 0.88))
    shoot(scene, cam, "left_posY", (0.0, 4.5, 0.88))
    shoot(scene, cam, "right_negY", (0.0, -4.5, 0.88))
    shoot(scene, cam, "back_negX", (-4.5, 0.0, 0.88))
    shoot(scene, cam, "shoulder_close", (4.0, 0.0, 1.35), target=(0.0, 0.0, 1.35), ortho_scale=1.0)
    log("DONE")


main()
