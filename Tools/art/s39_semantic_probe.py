"""Semantic probe: colour-class + spatial-region masks rendered as vertex colours.

Answers one question: on the first-version Tripo mesh (fully fused, 1 group at any
collision radius), can the cream coat / skin / hair be isolated well enough to cut?
"""
import json
import math
from pathlib import Path

import bpy
import numpy as np
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = Path(r"E:\gameset\Art\TripoAssets\S39\strip\sem")
OUT.mkdir(parents=True, exist_ok=True)
K = 1.7361111111111112  # raw units -> metres

for ob in list(bpy.data.objects):
    bpy.data.objects.remove(ob, do_unlink=True)
bpy.ops.import_scene.gltf(filepath=SRC)
ob = max([o for o in bpy.context.scene.objects if o.type == "MESH"], key=lambda o: len(o.data.vertices))
me = ob.data
me.calc_loop_triangles()
nface = len(me.polygons)
print("FACES", nface, "VERTS", len(me.vertices))

# ---------- per-face colour from the 4096 atlas ----------
img = None
for im in bpy.data.images:
    if im.size[0] > 1024 and ("Color" in im.name or "color" in im.name):
        img = im
        break
if img is None:
    img = max(bpy.data.images, key=lambda i: i.size[0] * i.size[1])
W, H = img.size
print("ATLAS", img.name, W, H)

px = np.empty(W * H * 4, dtype=np.float32)
img.pixels.foreach_get(px)
px = px.reshape(H, W, 4)

nl = len(me.loops)
uv = np.empty(nl * 2, dtype=np.float32)
me.uv_layers.active.data.foreach_get("uv", uv)
uv = uv.reshape(nl, 2)

nt = len(me.loop_triangles)
tloops = np.empty(nt * 3, dtype=np.int32)
me.loop_triangles.foreach_get("loops", tloops)
tloops = tloops.reshape(nt, 3)
tpoly = np.empty(nt, dtype=np.int32)
me.loop_triangles.foreach_get("polygon_index", tpoly)

tuv = uv[tloops]                       # (nt,3,2)
xi = np.clip((tuv[..., 0] * W).astype(np.int32), 0, W - 1)
yi = np.clip(((1.0 - tuv[..., 1]) * H).astype(np.int32), 0, H - 1)
cols = px[yi, xi, :3].mean(axis=1)     # (nt,3)

acc = np.zeros((nface, 3), dtype=np.float64)
cnt = np.zeros(nface, dtype=np.int64)
np.add.at(acc, tpoly, cols)
np.add.at(cnt, tpoly, 1)
cnt[cnt == 0] = 1
fcol = acc / cnt[:, None]

centre = np.empty(nface * 3, dtype=np.float32)
me.polygons.foreach_get("center", centre)
centre = centre.reshape(nface, 3) * K        # metres

# ---------- classify ----------
r, g, b = fcol[:, 0], fcol[:, 1], fcol[:, 2]
mx = fcol.max(axis=1)
mn = fcol.min(axis=1)
val = mx
sat = np.where(mx > 1e-6, (mx - mn) / np.maximum(mx, 1e-6), 0.0)
d = mx - mn
hue = np.zeros_like(mx)
nz = d > 1e-6
im_r = nz & (mx == r)
im_g = nz & (mx == g)
im_b = nz & (mx == b)
hue[im_r] = (60 * ((g[im_r] - b[im_r]) / d[im_r]) + 360) % 360
hue[im_g] = 60 * ((b[im_g] - r[im_g]) / d[im_g]) + 120
hue[im_b] = 60 * ((r[im_b] - g[im_b]) / d[im_b]) + 240

cls = np.full(nface, 6, dtype=np.int8)          # 6 = MID
cls[(hue > 330) | (hue < 25)] = 0               # RED 0
cls[((hue > 330) | (hue < 25)) & (sat <= 0.35)] = 6
cls[(hue >= 80) & (hue <= 170) & (sat > 0.25)] = 1   # GREEN 1
cls[(hue >= 25) & (hue <= 70) & (sat > 0.28)] = 2    # YELLOW 2
cls[(val < 0.30)] = 3                                # DARK 3
skin = (hue >= 5) & (hue <= 45) & (sat > 0.10) & (sat <= 0.40) & (val > 0.45)
cls[skin] = 4                                        # SKIN 4
cls[(val > 0.78) & ~skin] = 5                        # LIGHT 5

# ---------- spatial regions (metres) ----------
x, y, z = centre[:, 0], centre[:, 1], centre[:, 2]
LM = json.loads(Path(r"E:\gameset\Art\TripoAssets\S39\final\landmarks_r1.json").read_text(encoding="utf-8"))
J = LM["dyn_joints"]


def seg_dist(p, a, bpt):
    a = np.array(a, dtype=np.float64)
    bpt = np.array(bpt, dtype=np.float64)
    ab = bpt - a
    ap = p - a
    t = np.clip((ap @ ab) / max(ab @ ab, 1e-9), 0.0, 1.0)
    return np.linalg.norm(p - (a + t[:, None] * ab), axis=1)


P = centre.astype(np.float64)
armL = np.minimum.reduce([seg_dist(P, J["shoulderL"], J["elbowL"]),
                          seg_dist(P, J["elbowL"], J["wristL"])])
armR = np.minimum.reduce([seg_dist(P, J["shoulderR"], J["elbowR"]),
                          seg_dist(P, J["elbowR"], J["wristR"])])
legL = np.minimum.reduce([seg_dist(P, J["hipL"], J["kneeL"]),
                          seg_dist(P, J["kneeL"], J["ankleL"])])
legR = np.minimum.reduce([seg_dist(P, J["hipR"], J["kneeR"]),
                          seg_dist(P, J["kneeR"], J["ankleR"])])

torso = (z > 0.86) & (z < 1.42) & (armL > 0.10) & (armR > 0.10) & (legL > 0.10) & (legR > 0.10)
arms = ((armL < 0.10) | (armR < 0.10)) & (z > 0.80)
legs = ((legL < 0.10) | (legR < 0.10)) & (z < 0.95)
head = z >= 1.42

masks = {
    "coat_guess": torso | arms,
    "skin_guess": (cls == 4),
    "hair_guess": (z >= 1.42) & np.isin(cls, [3, 5, 6]),
    "dark_guess": (cls == 3),
}
stats = {k: int(v.sum()) for k, v in masks.items()}
stats["region"] = {"torso": int(torso.sum()), "arms": int(arms.sum()),
                   "legs": int(legs.sum()), "head": int(head.sum())}
stats["class"] = {str(i): int((cls == i).sum()) for i in range(7)}
print("STATS", json.dumps(stats))

# ---------- vertex-colour LUTs and renders ----------
col_layer = me.color_attributes.new(name="Probe", type="FLOAT_COLOR", domain="CORNER")
lut = {
    "coat_guess": ((1.0, 0.10, 0.10), (0.62, 0.62, 0.62)),
    "skin_guess": ((0.10, 0.85, 0.25), (0.62, 0.62, 0.62)),
    "hair_guess": ((0.15, 0.35, 1.00), (0.62, 0.62, 0.62)),
    "dark_guess": ((1.0, 0.55, 0.0), (0.62, 0.62, 0.62)),
}

scene = bpy.context.scene
scene.render.engine = "BLENDER_WORKBENCH"
scene.display.shading.light = "STUDIO"
scene.display.shading.color_type = "VERTEX"
scene.display.shading.show_shadows = False
scene.render.film_transparent = False
scene.render.resolution_x = 700
scene.render.resolution_y = 900

cam_data = bpy.data.cameras.new("ProbeCam")
cam_data.type = "ORTHO"
cam_data.ortho_scale = 2.0
cam = bpy.data.objects.new("ProbeCam", cam_data)
scene.collection.objects.link(cam)
scene.camera = cam

target = Vector((0.0, -0.11, 0.85))


def look_from(loc):
    cam.location = Vector(loc)
    d = target - cam.location
    cam.rotation_euler = d.to_track_quat("-Z", "Y").to_euler()


views = {"f": (0.0, -3.0, 0.85), "b": (0.0, 3.0, 0.85)}
lew = np.empty(len(me.loops) * 4, dtype=np.float32)
bad = np.empty(len(me.loops), dtype=np.int32)
me.polygons.foreach_get("loop_start", bad)
loop_total = np.empty(nface, dtype=np.int32)
me.polygons.foreach_get("loop_total", loop_total)
starts = bad.copy()
base = np.repeat(starts, loop_total)
offs = np.arange(len(me.loops)) - np.repeat(np.cumsum(loop_total) - loop_total, loop_total)
loop_face = np.repeat(np.arange(nface), loop_total)

for name, (on, off) in lut.items():
    m = masks[name]
    rgba = np.where(m[loop_face][:, None], np.array(on, dtype=np.float32),
                    np.array(off, dtype=np.float32))
    rgba = np.concatenate([rgba, np.ones((len(rgba), 1), dtype=np.float32)], axis=1).reshape(-1)
    col_layer.data.foreach_set("color", rgba)
    for vn, loc in views.items():
        look_from(loc)
        scene.render.filepath = str(OUT / f"{name}_{vn}.png")
        bpy.ops.render.render(write_still=True)
        print("RENDER", name, vn)

print("DONE")
