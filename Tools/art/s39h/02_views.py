"""S39h step 2: orientation check renders of the rescaled hifi (+X forward assumed).

Renders front(+X), side(-Y), top(+Z) at 900x1200 so arm/leg placement can be
read by eye before any rigid-part decision.  Reads the work .blend from step 1.
"""

import os

import bpy
from mathutils import Vector

WORK_BLEND = r"E:\gameset\Art\TripoAssets\S39\final\work\hifi_m.blend"
RENDERS = r"E:\gameset\Art\TripoAssets\S39\final\renders"


def log(message):
    print("[S39H-02] " + message, flush=True)


def setup(obj):
    scene = bpy.context.scene
    scene.render.engine = "BLENDER_EEVEE_NEXT"
    scene.render.resolution_x = 900
    scene.render.resolution_y = 1200
    scene.render.image_settings.file_format = "PNG"
    scene.view_settings.look = "AgX - Medium High Contrast"
    world = bpy.data.worlds.new("S39HWorld")
    world.use_nodes = True
    bg = world.node_tree.nodes["Background"]
    bg.inputs["Color"].default_value = (0.85, 0.86, 0.88, 1.0)
    bg.inputs["Strength"].default_value = 0.9
    scene.world = world
    for name, loc, energy in (
        ("Key", (4.0, -3.0, 3.0), 900.0),
        ("Fill", (-3.0, 3.0, 1.5), 480.0),
    ):
        data = bpy.data.lights.new(name, "AREA")
        data.energy = energy
        data.size = 3.0
        light = bpy.data.objects.new(name, data)
        scene.collection.objects.link(light)
        light.location = loc
        light.rotation_euler = (Vector((0, 0, 0.9)) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
    cam_data = bpy.data.cameras.new("S39HCam")
    cam_data.type = "ORTHO"
    cam_data.ortho_scale = 2.2
    cam = bpy.data.objects.new("S39HCam", cam_data)
    scene.collection.objects.link(cam)
    scene.camera = cam
    return scene, cam


def shoot(scene, cam, name, location):
    target = Vector((0.0, 0.0, 0.88))
    cam.location = location
    cam.rotation_euler = (target - Vector(location)).to_track_quat("-Z", "Y").to_euler()
    out = os.path.join(RENDERS, "orient_%s.png" % name)
    scene.render.filepath = out
    bpy.ops.render.render(write_still=True)
    log("rendered " + out)


def main():
    bpy.ops.wm.open_mainfile(filepath=WORK_BLEND)
    obj = bpy.data.objects["CHAR_HiFi"]
    scene, cam = setup(obj)
    shoot(scene, cam, "front_posX", (4.5, 0.0, 0.88))
    shoot(scene, cam, "side_negY", (0.0, -4.5, 0.88))
    shoot(scene, cam, "top_posZ", (0.001, 0.0, 6.0))
    log("DONE")


main()
