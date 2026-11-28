# -*- coding: utf-8 -*-
"""Top-to-bottom QA ladder: one orthographic crop per body section.

    blender -b --factory-startup --python Tools/art/_s39j_ladder.py

Opens person_body.blend, applies s39_tex.fix_skin_mix (the imported BodySkin
evaluates to pure white otherwise) and renders a fixed ladder of crops from
head to feet, so a top-down fix pass can be verified section by section.
Outputs parts/lad_<name>.png; stitch them with _s39j_sheet.py.
"""
import bpy
import os
import sys
from mathutils import Vector

PARTS = r"E:\gameset\Art\TripoAssets\S39\parts"
BLEND = os.path.join(PARTS, "person_body.blend")
sys.path.insert(0, r"E:\gameset\Tools\art")

# (name, centre, view direction, ortho scale)
LADDER = [
    ("01_head",      (0.190, -0.030, 1.548), (1.00, -0.22, 0.06), 0.42),
    ("02_neck",      (0.190,  0.000, 1.420), (0.90, -0.40, 0.12), 0.30),
    ("03_shoulder",  (0.190,  0.120, 1.330), (0.55, -0.70, 0.48), 0.40),
    ("04_chest",     (0.205,  0.050, 1.240), (0.90, -0.45, 0.16), 0.45),
    ("05_waist",     (0.190,  0.080, 1.080), (0.85, -0.50, 0.12), 0.42),
    ("06_hip",       (0.210,  0.150, 0.870), (0.70, -0.65, 0.25), 0.55),
    ("07_thigh",     (0.260,  0.160, 0.720), (0.75, -0.60, 0.20), 0.45),
    ("08_knee",      (0.240,  0.130, 0.520), (0.80, -0.55, 0.20), 0.40),
    ("09_shin",      (0.200,  0.100, 0.340), (0.80, -0.55, 0.20), 0.45),
    ("10_ankle",     (0.300,  0.150, 0.160), (0.80, -0.50, 0.26), 0.34),
    ("11_foot",      (0.400,  0.200, 0.100), (0.85, -0.42, 0.32), 0.32),
    ("12_hand_l",    (0.215,  0.208, 1.575), (0.55, -0.80, 0.18), 0.30),
]


def log(*a):
    print("DSH:", *a, flush=True)


def lookup(name, loc, energy, size, col):
    lo = bpy.data.objects.get(name)
    if lo:
        return
    ld = bpy.data.lights.new(name, "AREA")
    ld.energy = energy
    ld.size = size
    ld.color = col
    lo = bpy.data.objects.new(name, ld)
    bpy.context.scene.collection.objects.link(lo)
    lo.location = Vector((0.0, 0.0, 1.0)) + Vector(loc)
    c = lo.constraints.new("TRACK_TO")
    c.track_axis = "TRACK_NEGATIVE_Z"
    c.up_axis = "UP_Y"
    tgt = bpy.data.objects.get("tgt_" + name)
    if tgt is None:
        tgt = bpy.data.objects.new("tgt_" + name, None)
        tgt.location = (0.0, 0.0, 1.0)
        bpy.context.scene.collection.objects.link(tgt)
    c.target = tgt


def main():
    bpy.ops.wm.open_mainfile(filepath=BLEND)
    for name, loc, energy, size, col in (
            ("key", (2.6, -2.2, 3.0), 55.0, 4.0, (1.0, 0.97, 0.92)),
            ("fill", (-2.8, -1.8, 1.3), 20.0, 5.0, (0.86, 0.90, 1.0)),
            ("rim", (-1.0, 2.8, 2.3), 40.0, 4.0, (0.95, 0.96, 1.0))):
        lookup(name, loc, energy, size, col)
    meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    for o in meshes:
        o.hide_render = o.name != "person_body"
    try:
        from s39_tex import fix_skin_mix
        fix_skin_mix(meshes)
    except Exception as e:
        log("SKINFIX FAIL", e)

    sc = bpy.context.scene
    sc.render.engine = "BLENDER_EEVEE_NEXT"
    sc.eevee.taa_render_samples = 24
    sc.view_settings.view_transform = "AgX"
    try:
        sc.view_settings.look = "AgX - Medium High Contrast"
    except Exception:
        pass
    sc.view_settings.exposure = -0.90
    if sc.world is None:
        sc.world = bpy.data.worlds.new("W")
    sc.world.use_nodes = True
    bg = sc.world.node_tree.nodes["Background"]
    bg.inputs[0].default_value = (0.62, 0.62, 0.63, 1)
    bg.inputs[1].default_value = 0.85
    cd = bpy.data.objects.new("LadCam", bpy.data.cameras.new("LadCam"))
    sc.collection.objects.link(cd)
    cd.data.type = "ORTHO"
    sc.camera = cd
    sc.render.resolution_x = 700
    sc.render.resolution_y = 700
    for name, ctr, direction, scale in LADDER:
        cd.data.ortho_scale = scale
        cd.location = Vector(ctr) + Vector(direction).normalized() * 6.0
        cd.rotation_euler = (Vector(ctr) - cd.location).to_track_quat("-Z", "Y").to_euler()
        sc.render.filepath = os.path.join(PARTS, "lad_%s.png" % name)
        bpy.ops.render.render(write_still=True)
        log("LAD", name)
    log("DONE")


main()
