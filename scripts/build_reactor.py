# -*- coding: utf-8 -*-
"""Endfield-style nuclear fission reactor.
Palette: white only + fluorescent yellow (no third hue, no text/decals).
Units: metres, machine axis X=0/Y=0, floor Z=0, crown height ~3.00 m.
Run: blender -b --factory-startup -P build_reactor.py
"""
import bpy
import bmesh
import math
import os
from math import radians, pi, cos, sin
from mathutils import Matrix, Vector

WK = "E:/gameset"
BLEND_OUT = WK + "/models/reactor_v001.blend"
REND = WK + "/renders"

# --------------------------------------------------------------------------- utils
def srgb_to_lin(c):
    return tuple((v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4) for v in c)


def mat_pbr(name, srgb, rough, metal=0.0, emit=None, es=0.0, coat=0.0):
    m = bpy.data.materials.get(name)
    if m:
        return m
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    b = next(n for n in m.node_tree.nodes if n.type == "BSDF_PRINCIPLED")
    lin = srgb_to_lin(srgb)
    b.inputs["Base Color"].default_value = (*lin, 1.0)
    b.inputs["Roughness"].default_value = rough
    b.inputs["Metallic"].default_value = metal
    if "Coat Weight" in b.inputs:
        b.inputs["Coat Weight"].default_value = coat
        b.inputs["Coat Roughness"].default_value = 0.10
    if emit:
        b.inputs["Emission Color"].default_value = (*srgb_to_lin(emit), 1.0)
        b.inputs["Emission Strength"].default_value = es
    m.diffuse_color = (*lin, 1.0)
    return m


def ensure_col(name):
    c = bpy.data.collections.get(name)
    if c is None:
        c = bpy.data.collections.new(name)
        bpy.context.scene.collection.children.link(c)
    return c


def emit_obj(name, bm, mat, coll, matrix=None, smooth=True, angle=32.0):
    if matrix is not None:
        bmesh.ops.transform(bm, matrix=matrix, verts=bm.verts)
    for f in bm.faces:
        f.smooth = smooth
    if smooth:
        for e in bm.edges:
            if len(e.link_faces) == 2:
                e.smooth = e.calc_face_angle(0.0) < radians(angle)
            else:
                e.smooth = False
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    ob = bpy.data.objects.new(name, me)
    coll.objects.link(ob)
    if mat:
        me.materials.append(mat)
    return ob


def lathe_bm(profile, segments=64, closed=False, a0=0.0):
    """Revolve a (z, r) polyline around Z. r==0 -> pole vertex."""
    bm = bmesh.new()
    rings = []
    for (z, r) in profile:
        if r <= 1e-7:
            rings.append(("P", bm.verts.new((0.0, 0.0, z))))
        else:
            vs = []
            for i in range(segments):
                a = a0 + 2.0 * pi * i / segments
                vs.append(bm.verts.new((r * cos(a), r * sin(a), z)))
            rings.append(("R", vs))
    idx = list(range(len(rings))) + ([0] if closed else [])
    for k in range(len(idx) - 1):
        (t0, d0), (t1, d1) = rings[idx[k]], rings[idx[k + 1]]
        if t0 == "R" and t1 == "R":
            for i in range(segments):
                j = (i + 1) % segments
                bm.faces.new((d0[i], d0[j], d1[j], d1[i]))
        elif t0 == "P" and t1 == "R":
            for i in range(segments):
                j = (i + 1) % segments
                bm.faces.new((d0, d1[i], d1[j]))
        elif t0 == "R" and t1 == "P":
            for i in range(segments):
                j = (i + 1) % segments
                bm.faces.new((d0[i], d0[j], d1))
    return bm


def chamfer_bm(bm, off=0.010, seg=1):
    try:
        bmesh.ops.bevel(bm, geom=bm.edges[:], offset=off, offset_type="OFFSET",
                        segments=seg, profile=0.5, affect="EDGES", clamp_overlap=True)
    except Exception as exc:  # keep geometry valid even if bevel API shifts
        print("[WARN] bevel skipped:", exc)
    return bm


def box_bm(sx, sy, sz, bevel=0.0):
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    bmesh.ops.scale(bm, vec=Vector((sx, sy, sz)), verts=bm.verts[:])
    if bevel > 0:
        chamfer_bm(bm, bevel)
    return bm


def torus_bm(R, r, cz=0.0, seg=64, rseg=14):
    bm = bmesh.new()
    rings = []
    for i in range(seg):
        a = 2.0 * pi * i / seg
        ring = []
        for j in range(rseg):
            b = 2.0 * pi * j / rseg
            ring.append(bm.verts.new(((R + r * cos(b)) * cos(a),
                                      (R + r * cos(b)) * sin(a),
                                      cz + r * sin(b))))
        rings.append(ring)
    for i in range(seg):
        i2 = (i + 1) % seg
        for j in range(rseg):
            j2 = (j + 1) % rseg
            bm.faces.new((rings[i][j], rings[i2][j], rings[i2][j2], rings[i][j2]))
    return bm


def M_front(angle_deg, radius, z):
    """Place a -Y-oriented part on a circle: rotate about Z, then push out to radius."""
    return (Matrix.Rotation(radians(angle_deg), 4, "Z")
            @ Matrix.Translation((0.0, -radius, z)))


def M_xy(x, y, z=0.0):
    return Matrix.Translation((x, y, z))


def washer(ri, ro, z0, z1):
    return [(z0, ri), (z1, ri), (z1, ro), (z0, ro)]


def cyl(ro, z0, z1, cham=0.0):
    if cham > 0:
        return [(z0, 0.0), (z0, ro - cham), (z0 + cham, ro),
                (z1 - cham, ro), (z1, ro - cham), (z1, 0.0)]
    return [(z0, 0.0), (z0, ro), (z1, ro), (z1, 0.0)]


# --------------------------------------------------------------------------- scene
def clear_startup():
    for nm, typ in (("Cube", "MESH"), ("Camera", "CAMERA"), ("Light", "LIGHT")):
        ob = bpy.data.objects.get(nm)
        if ob and ob.type == typ and not ob.users_collection[0].name.startswith("COL-"):
            bpy.data.objects.remove(ob, do_unlink=True)
            print("[CLEAN] removed startup", nm)


def build_model():
    COL = ensure_col("COL-Reactor")
    M_W = mat_pbr("MAT-White", (0.906, 0.912, 0.900), 0.26, 0.03, coat=0.30)
    M_WS = mat_pbr("MAT-WhiteShell", (0.760, 0.768, 0.752), 0.38, 0.06, coat=0.10)
    M_WD = mat_pbr("MAT-WhiteDeep", (0.620, 0.628, 0.610), 0.46, 0.04)
    M_Y = mat_pbr("MAT-FluoroYellow", (0.780, 0.840, 0.000), 0.30, 0.0, coat=0.12)
    M_G = mat_pbr("MAT-YellowGlow", (0.330, 0.380, 0.000), 0.50, 0.0,
                  emit=(0.860, 1.000, 0.000), es=1.05)
    M_GS = mat_pbr("MAT-YellowGlowSoft", (0.290, 0.330, 0.000), 0.52, 0.0,
                   emit=(0.840, 0.980, 0.000), es=0.70)

    SEG = 64
    N8 = 8
    A8 = pi / 8.0

    # ---------------- base plinth (octagonal, 2 steps + glow band) ----------------
    b = lathe_bm([(0.000, 0.0), (0.000, 0.900), (0.090, 0.900), (0.090, 0.0)], N8, a0=A8)
    emit_obj("GEO-Base_Lower", chamfer_bm(b, 0.011), M_WS, COL, smooth=False)
    emit_obj("GEO-Base_Glow",
             lathe_bm([(0.090, 0.0), (0.090, 0.872), (0.125, 0.872), (0.125, 0.0)],
                      N8, a0=A8), M_GS, COL, smooth=False)
    b = lathe_bm([(0.125, 0.0), (0.125, 0.845), (0.215, 0.845), (0.215, 0.0)], N8, a0=A8)
    emit_obj("GEO-Base_Mid", chamfer_bm(b, 0.009), M_W, COL, smooth=False)
    b = lathe_bm([(0.215, 0.0), (0.215, 0.800), (0.248, 0.800), (0.248, 0.0)], N8, a0=A8)
    emit_obj("GEO-Base_Pad", chamfer_bm(b, 0.006), M_WD, COL, smooth=False)

    # ---------------- main column : single octagonal housing ----------------
    emit_obj("GEO-Housing",
             lathe_bm([(0.240, 0.0), (0.240, 0.755), (1.950, 0.755), (1.950, 0.0)],
                      N8, a0=A8), M_W, COL, smooth=False)

    # corner posts framing every facet (split by the mid flange)
    for k in range(8):
        a = 22.5 + 45.0 * k
        emit_obj("GEO-Corner_Post_lo_%02d" % k,
                 box_bm(0.066, 0.062, 0.990, bevel=0.006), M_WS, COL,
                 matrix=M_front(a, 0.752, 0.767), smooth=False)
        emit_obj("GEO-Corner_Post_hi_%02d" % k,
                 box_bm(0.066, 0.062, 0.632, bevel=0.006), M_WS, COL,
                 matrix=M_front(a, 0.752, 1.636), smooth=False)

    # foot flange grounding the housing
    b = lathe_bm([(0.248, 0.0), (0.248, 0.790), (0.286, 0.790),
                  (0.302, 0.758), (0.302, 0.0)], N8, a0=A8)
    emit_obj("GEO-Foot_Flange", chamfer_bm(b, 0.005), M_WS, COL, smooth=False)

    # glowing sight slits (front facet carries the hatch)
    for k in range(8):
        a = 45.0 * k
        if abs(a - 270.0) < 1.0:
            continue
        emit_obj("GEO-Sight_Slit_%02d" % k,
                 box_bm(0.052, 0.060, 0.660, bevel=0.007), M_G, COL,
                 matrix=M_front(a, 0.712, 0.870), smooth=False)

    # ---------------- bolted mid flange ----------------
    b = lathe_bm([(1.258, 0.0), (1.258, 0.800), (1.310, 0.800),
                  (1.332, 0.762), (1.332, 0.0)], N8, a0=A8)
    emit_obj("GEO-Mid_Flange", chamfer_bm(b, 0.006), M_WS, COL, smooth=False)
    for k in range(8):
        a = 45.0 * k
        emit_obj("GEO-Flange_Bolt_%02d" % k,
                 box_bm(0.052, 0.046, 0.030, bevel=0.004), M_Y, COL,
                 matrix=M_front(a, 0.752, 1.288), smooth=False)

    # ---------------- head cap ----------------
    emit_obj("GEO-Head_Cap",
             lathe_bm([(1.950, 0.0), (1.950, 0.600), (2.420, 0.600),
                       (2.482, 0.545), (2.560, 0.470), (2.560, 0.0)], N8, a0=A8),
             M_W, COL, smooth=False)
    emit_obj("GEO-Shoulder_Glow",
             lathe_bm(washer(0.700, 0.752, 1.950, 1.968), N8, closed=True, a0=A8),
             M_G, COL, smooth=False)
    for k in range(8):
        a = 22.5 + 45.0 * k
        emit_obj("GEO-Head_Rib_%02d" % k,
                 box_bm(0.050, 0.040, 0.240, bevel=0.005), M_WS, COL,
                 matrix=M_front(a, 0.598, 2.180), smooth=False)
    emit_obj("GEO-Head_Band",
             lathe_bm(washer(0.603, 0.616, 2.300, 2.362), N8, closed=True, a0=A8),
             M_Y, COL, smooth=False)

    # ---------------- crown ----------------
    emit_obj("GEO-Crown_Glow",
             lathe_bm(washer(0.338, 0.378, 2.556, 2.568), N8, closed=True, a0=A8),
             M_GS, COL, smooth=False)

    for k in range(6):
        a = 60.0 * k
        m = M_xy(0.300 * cos(radians(a)), 0.300 * sin(radians(a)))
        emit_obj("GEO-Rod_Housing_%02d" % k,
                 lathe_bm(cyl(0.078, 2.560, 2.880, 0.014), 32), M_W, COL, matrix=m)
        emit_obj("GEO-Rod_Cap_%02d" % k,
                 lathe_bm([(2.875, 0.0), (2.875, 0.040), (2.898, 0.052),
                           (3.076, 0.052), (3.100, 0.040), (3.100, 0.0)], 32),
                 M_G, COL, matrix=m)

    emit_obj("GEO-Hub_Housing", lathe_bm(cyl(0.125, 2.560, 3.020, 0.018), 32), M_WS, COL)
    emit_obj("GEO-Hub_Glow",
             lathe_bm(washer(0.127, 0.142, 2.720, 2.790), 32, closed=True), M_G, COL)
    emit_obj("GEO-Hub_Tip",
             lathe_bm([(3.016, 0.0), (3.016, 0.076), (3.052, 0.062),
                       (3.100, 0.038), (3.100, 0.0)], 32), M_G, COL)

    # ---------------- front access hatch (-Y facet of the housing) ----------------
    emit_obj("GEO-Hatch_Frame",
             box_bm(0.372, 0.070, 0.560, bevel=0.008), M_Y, COL,
             matrix=M_xy(0.0, -0.733, 0.870), smooth=False)
    emit_obj("GEO-Hatch_Plate",
             box_bm(0.300, 0.086, 0.480, bevel=0.009), M_WS, COL,
             matrix=M_xy(0.0, -0.746, 0.870), smooth=False)
    emit_obj("GEO-Hatch_Handle",
             box_bm(0.078, 0.030, 0.026, bevel=0.005), M_Y, COL,
             matrix=M_xy(0.0, -0.800, 1.056), smooth=False)

    # ---------------- root + origins ----------------
    root = bpy.data.objects.new("GEO-Reactor_Root", None)
    COL.objects.link(root)
    root.empty_display_type = "PLAIN_AXES"
    root.empty_display_size = 0.5

    objs = [o for o in COL.objects if o.type == "MESH"]
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    try:
        bpy.ops.object.origin_set(type="ORIGIN_GEOMETRY", center="BOUNDS")
    except Exception as exc:
        print("[WARN] origin_set:", exc)
    for o in objs:
        o.parent = root

    tris = 0
    for o in objs:
        o.data.update()
        tris += sum(max(0, len(p.vertices) - 2) for p in o.data.polygons)
    zs = []
    for o in objs:
        for v in o.bound_box:
            zs.append((o.matrix_world @ Vector(v)).z)
    print("[MODEL] objects=%d tris=%d bbox_z=%.3f..%.3f" % (len(objs), tris, min(zs), max(zs)))
    return COL


# --------------------------------------------------------------------------- studio
def aim(ob, target):
    d = Vector(target) - ob.location
    ob.rotation_euler = d.to_track_quat("-Z", "Y").to_euler()


def add_area(name, loc, target, size, energy, color=(1, 1, 1), size_y=None, shape="RECTANGLE"):
    ld = bpy.data.lights.new(name, "AREA")
    ld.shape = shape
    ld.size = size
    ld.size_y = size_y if size_y else size
    ld.energy = energy
    ld.color = color
    ob = bpy.data.objects.new(name, ld)
    bpy.context.scene.collection.objects.link(ob)
    ob.location = loc
    aim(ob, target)
    return ob


def build_studio():
    COL = ensure_col("COL-Studio")
    sc = bpy.context.scene

    M_FL = mat_pbr("MAT-StudioFloor", (0.048, 0.051, 0.055), 0.55, 0.0)
    bm = bmesh.new()
    bmesh.ops.create_grid(bm, x_segments=1, y_segments=1, size=20.0)
    fl = emit_obj("ENV-Floor", bm, M_FL, COL, smooth=False)

    add_area("LGT-Key", (-5.2, -6.0, 4.2), (0, 0, 1.35), 5.0, 430.0, (1.0, 0.972, 0.930))
    add_area("LGT-Fill", (6.0, -3.0, 2.2), (0, 0, 1.35), 4.0, 150.0, (0.895, 0.945, 1.0))
    add_area("LGT-Rim", (2.0, 5.6, 3.4), (0, 0, 1.60), 2.4, 520.0, (1.0, 1.0, 1.0), size_y=6.0)

    w = bpy.data.worlds.get("World") or bpy.data.worlds.new("World")
    sc.world = w
    w.use_nodes = True
    bg = next(n for n in w.node_tree.nodes if n.type == "BACKGROUND")
    bg.inputs[0].default_value = (0.016, 0.018, 0.021, 1.0)
    bg.inputs[1].default_value = 1.0

    cd = bpy.data.cameras.new("CAM-Hero")
    cd.lens = 78.0
    cd.sensor_width = 36.0
    cam = bpy.data.objects.new("CAM-Hero", cd)
    COL.objects.link(cam)
    cam.location = (-5.15, -6.55, 2.55)
    aim(cam, (0, 0, 1.62))
    sc.camera = cam

    cd2 = bpy.data.cameras.new("CAM-Detail")
    cd2.lens = 62.0
    cd2.sensor_width = 36.0
    cam2 = bpy.data.objects.new("CAM-Detail", cd2)
    COL.objects.link(cam2)
    cam2.location = (-2.30, -2.85, 2.55)
    aim(cam2, (0, 0, 2.35))

    cd3 = bpy.data.cameras.new("CAM-Back")
    cd3.lens = 78.0
    cd3.sensor_width = 36.0
    cam3 = bpy.data.objects.new("CAM-Back", cd3)
    COL.objects.link(cam3)
    cam3.location = (4.10, 5.60, 2.70)
    aim(cam3, (0, 0, 1.58))

    # render settings
    sc.render.engine = "CYCLES"
    try:
        sc.cycles.device = "CPU"
        sc.cycles.samples = 160
        sc.cycles.use_denoising = True
        sc.cycles.max_bounces = 8
        sc.cycles.caustics_reflective = False
        sc.cycles.caustics_refractive = False
    except Exception as exc:
        print("[WARN] cycles settings:", exc)
    sc.render.resolution_x = 1200
    sc.render.resolution_y = 1500
    sc.render.resolution_percentage = 100
    sc.render.film_transparent = False
    sc.render.image_settings.file_format = "PNG"
    sc.view_settings.view_transform = "Standard"
    sc.view_settings.look = "None"
    sc.view_settings.exposure = 0.0
    print("[STUDIO] engine=%s" % sc.render.engine)
    return COL


def main():
    clear_startup()
    build_model()
    build_studio()
    bpy.ops.wm.save_as_mainfile(filepath=BLEND_OUT)
    print("[SAVE]", BLEND_OUT)


main()
