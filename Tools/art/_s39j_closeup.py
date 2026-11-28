# -*- coding: utf-8 -*-
"""Round-3 QA close-ups: feet (5 toes) / hands (split fingers) / hip+knee seams.

    blender -b --factory-startup --python Tools/art/_s39j_closeup.py

Opens person_body.blend (already re-imported from the delivered glb, so the
materials are plain glTF ones), applies s39_tex.fix_skin_mix() because the
imported BodySkin evaluates to pure white otherwise, and renders tight
orthographic crops with EEVEE + AgX, exposure -0.90.
"""
import bpy
import os
import sys
from mathutils import Vector

PARTS = r"E:\gameset\Art\TripoAssets\S39\parts"
BLEND = os.path.join(PARTS, "person_body.blend")
sys.path.insert(0, r"E:\gameset\Tools\art")


def log(*a):
    print("DSH:", *a, flush=True)


def add_lights():
    sc = bpy.context.scene
    for name, loc, energy, size, col in (
            ("key", (2.6, -2.2, 3.0), 55.0, 4.0, (1.0, 0.97, 0.92)),
            ("fill", (-2.8, -1.8, 1.3), 20.0, 5.0, (0.86, 0.90, 1.0)),
            ("rim", (-1.0, 2.8, 2.3), 40.0, 4.0, (0.95, 0.96, 1.0))):
        if bpy.data.objects.get(name):
            continue
        ld = bpy.data.lights.new(name, "AREA")
        ld.energy = energy
        ld.size = size
        ld.color = col
        lo = bpy.data.objects.new(name, ld)
        sc.collection.objects.link(lo)
        lo.location = Vector((0.0, 0.0, 1.0)) + Vector(loc)
        c = lo.constraints.new("TRACK_TO")
        c.track_axis = "TRACK_NEGATIVE_Z"
        c.up_axis = "UP_Y"
        tgt = bpy.data.objects.get("tgt_" + name)
        if tgt is None:
            tgt = bpy.data.objects.new("tgt_" + name, None)
            tgt.location = (0.0, 0.0, 1.0)
            sc.collection.objects.link(tgt)
        c.target = tgt


def shot(name, ctr, direction, scale, w=900, h=900):
    sc = bpy.context.scene
    sc.render.engine = "BLENDER_EEVEE_NEXT"
    sc.eevee.taa_render_samples = 32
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
    cd = bpy.data.objects.get("QCam")
    if cd is None:
        cd = bpy.data.objects.new("QCam", bpy.data.cameras.new("QCam"))
        sc.collection.objects.link(cd)
    cd.data.type = "ORTHO"
    cd.data.ortho_scale = scale
    cd.location = Vector(ctr) + Vector(direction).normalized() * 6.0
    cd.rotation_euler = (Vector(ctr) - cd.location).to_track_quat("-Z", "Y").to_euler()
    sc.camera = cd
    sc.render.resolution_x = w
    sc.render.resolution_y = h
    sc.render.filepath = os.path.join(PARTS, "%s.png" % name)
    bpy.ops.render.render(write_still=True)
    log("QA", sc.render.filepath)


def main():
    bpy.ops.wm.open_mainfile(filepath=BLEND)
    add_lights()
    meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    for o in meshes:
        o.hide_render = o.name != "person_body"
    try:
        from s39_tex import fix_skin_mix
        fix_skin_mix(meshes)
    except Exception as e:
        log("SKINFIX FAIL", e)
    shot("qa_feet", (0.16, 0.10, 0.10), (0.55, -0.72, 0.42), 0.72)
    shot("qa_foot_l", (0.40, 0.20, 0.10), (0.85, -0.42, 0.32), 0.30)
    shot("qa_hand_l", (0.215, 0.208, 1.575), (0.55, -0.80, 0.18), 0.30)
    shot("qa_hand_r", (0.164, -0.145, 1.083), (0.35, -0.90, 0.30), 0.38)
    shot("qa_seam_hip", (0.28, 0.19, 0.80), (0.75, -0.62, 0.22), 0.34)
    shot("qa_seam_knee", (0.24, 0.13, 0.54), (0.80, -0.55, 0.24), 0.44)
    shot("qa_head", (0.195, -0.03, 1.545), (1.0, -0.10, 0.05), 0.40)
    log("DONE")


main()
