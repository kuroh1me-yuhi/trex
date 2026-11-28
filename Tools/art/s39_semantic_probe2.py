"""Semantic probe v2 — fixes: world-space coords (glTF is Y-up), sRGB conversion, POINT-domain colours."""
import json
from pathlib import Path

import bpy
import numpy as np
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = Path(r"E:\gameset\Art\TripoAssets\S39\strip\sem")
OUT.mkdir(parents=True, exist_ok=True)
K = 1.7361111111111112

for ob in list(bpy.data.objects):
    bpy.data.objects.remove(ob, do_unlink=True)
bpy.ops.import_scene.gltf(filepath=SRC)
ob = max([o for o in bpy.context.scene.objects if o.type == "MESH"], key=lambda o: len(o.data.vertices))
me = ob.data
me.calc_loop_triangles()
nface = len(me.polygons)
nloop = len(me.loops)
nvert = len(me.vertices)
print("FACES", nface, "LOOPS", nloop, "VERTS", nvert)

mw = np.array(ob.matrix_world, dtype=np.float64)
loc = np.empty(nvert * 3, dtype=np.float32)
me.vertices.foreach_get("co", loc)
loc = loc.reshape(nvert, 3).astype(np.float64)
wloc = loc @ mw[:3, :3].T + mw[:3, 3]
print("WORLD_BOUNDS", np.round(wloc.min(axis=0), 4).tolist(), np.round(wloc.max(axis=0), 4).tolist())

# ---- atlas sampling (linear -> sRGB) ----
img = max(bpy.data.images, key=lambda i: i.size[0] * i.size[1])
W, H = img.size
print("ATLAS", img.name, W, H)
px = np.empty(W * H * 4, dtype=np.float32)
img.pixels.foreach_get(px)
px = px.reshape(H, W, 4)[..., :3]


def lin2srgb(c):
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * np.power(np.clip(c, 0, None), 1 / 2.4) - 0.055)


px = lin2srgb(px)

uv = np.empty(nloop * 2, dtype=np.float32)
me.uv_layers.active.data.foreach_get("uv", uv)
uv = uv.reshape(nloop, 2)
tloops = np.empty(nface * 3, dtype=np.int32)
me.loop_triangles.foreach_get("loops", tloops)
tloops = tloops.reshape(nface, 3)
tuv = uv[tloops]
xi = np.clip((tuv[..., 0] * W).astype(np.int32), 0, W - 1)
yi = np.clip(((1.0 - tuv[..., 1]) * H).astype(np.int32), 0, H - 1)
fcol = px[yi, xi, :].mean(axis=1)          # (nface,3) sRGB 0..1

loop_total = np.empty(nface, dtype=np.int32)
me.polygons.foreach_get("loop_total", loop_total)
loop_face = np.repeat(np.arange(nface), loop_total)

# ---- classify ----
r, g, b = fcol[:, 0], fcol[:, 1], fcol[:, 2]
mx = fcol.max(axis=1)
mn = fcol.min(axis=1)
val = mx
d = mx - mn
sat = np.where(mx > 1e-6, d / np.maximum(mx, 1e-6), 0.0)
hue = np.zeros_like(mx)
nz = d > 1e-6
im_r = nz & (mx == r)
im_g = nz & (mx == g) & ~im_r
im_b = nz & ~im_r & ~im_g
hue[im_r] = (60 * ((g[im_r] - b[im_r]) / d[im_r]) + 360) % 360
hue[im_g] = 60 * ((b[im_g] - r[im_g]) / d[im_g]) + 120
hue[im_b] = 60 * ((r[im_b] - g[im_b]) / d[im_b]) + 240

NAMES = ["RED", "GREEN", "YELLOW", "DARK", "SKIN", "LIGHT", "MID"]
cls = np.full(nface, 6, dtype=np.int8)
cls[(val < 0.32)] = 3
skin = (hue >= 5) & (hue <= 45) & (sat > 0.06) & (sat <= 0.38) & (val > 0.50)
cls[skin] = 4
cls[((hue > 330) | (hue < 25)) & (sat > 0.35) & (val > 0.25)] = 0
cls[(hue >= 80) & (hue <= 170) & (sat > 0.25)] = 1
cls[(hue >= 25) & (hue <= 70) & (sat > 0.28) & (val > 0.3)] = 2
cls[(val > 0.80) & ~skin] = 5
class_stats = {f"{i}_{NAMES[i]}": int((cls == i).sum()) for i in range(7)}
print("CLASS", json.dumps(class_stats))

# ---- spatial regions in world metres ----
LM = json.loads(Path(r"E:\gameset\Art\TripoAssets\S39\final\landmarks_r1.json").read_text(encoding="utf-8"))
J = LM["dyn_joints"]
# dyn_joints are already in metres on the *raw* model; world bounds should match
print("LM_SPAN", J["handL"], J["ankleL"])

fcen = np.empty(nface * 3, dtype=np.float32)
me.polygons.foreach_get("center", fcen)
fcen_w = fcen.reshape(nface, 3).astype(np.float64) @ mw[:3, :3].T + mw[:3, 3]


def seg_dist(p, a, bb):
    a = np.array(a, dtype=np.float64)
    bb = np.array(bb, dtype=np.float64)
    ab = bb - a
    t = np.clip(((p - a) @ ab) / max(ab @ ab, 1e-9), 0.0, 1.0)
    return np.linalg.norm(p - (a + t[:, None] * ab), axis=1)


P = fcen_w
armL = np.minimum.reduce([seg_dist(P, J["shoulderL"], J["elbowL"]), seg_dist(P, J["elbowL"], J["wristL"])])
armR = np.minimum.reduce([seg_dist(P, J["shoulderR"], J["elbowR"]), seg_dist(P, J["elbowR"], J["wristR"])])
legL = np.minimum.reduce([seg_dist(P, J["hipL"], J["kneeL"]), seg_dist(P, J["kneeL"], J["ankleL"])])
legR = np.minimum.reduce([seg_dist(P, J["hipR"], J["kneeR"]), seg_dist(P, J["kneeR"], J["ankleR"])])
z = P[:, 2]

torso = (z > 0.86) & (z < 1.42) & (armL > 0.10) & (armR > 0.10) & (legL > 0.10) & (legR > 0.10)
arms = (np.minimum(armL, armR) < 0.10)
legs = (np.minimum(legL, legR) < 0.12)
head = z >= 1.42
print("REGION", json.dumps({"torso": int(torso.sum()), "arms": int(arms.sum()),
                            "legs": int(legs.sum()), "head": int(head.sum()), "total": nface}))

masks = {
    "coat_guess": (torso | arms) & np.isin(cls, [5, 6]),
    "skin_guess": (cls == 4),
    "hair_guess": head & np.isin(cls, [3, 5, 6]),
    "torso_region": torso,
}
print("MASK", json.dumps({k: int(v.sum()) for k, v in masks.items()}))

# ---- POINT-domain masks + render ----
face2loop_rgba = {}


def render_mask(name, face_mask):
    vmask = np.zeros(nvert, dtype=bool)
    vmask[loop_face[face_mask[loop_face]]] = True
    rgba = np.where(vmask[:, None], np.array([1.0, 0.12, 0.12, 1.0]), np.array([0.60, 0.60, 0.60, 1.0])).astype(np.float32)
    attr = me.color_attributes.get("Probe")
    if attr is None:
        attr = me.color_attributes.new(name="Probe", type="FLOAT_COLOR", domain="POINT")
    attr.data.foreach_set("color", rgba.reshape(-1))
    me.color_attributes.active_color = attr
    for vn, camloc in (("f", (0.0, -3.0, 0.9)), ("b", (0.0, 3.0, 0.9))):
        cam.location = Vector(camloc)
        cam.rotation_euler = (Vector((0.0, 0.0, 0.9)) - cam.location).to_track_quat("-Z", "Y").to_euler()
        scene.render.filepath = str(OUT / f"{name}_{vn}.png")
        bpy.ops.render.render(write_still=True)
    print("RENDER", name, "verts", int(vmask.sum()))


scene = bpy.context.scene
scene.render.engine = "BLENDER_WORKBENCH"
scene.display.shading.light = "STUDIO"
scene.display.shading.color_type = "VERTEX"
scene.display.shading.show_shadows = False
scene.render.resolution_x = 700
scene.render.resolution_y = 900
cam_data = bpy.data.cameras.new("ProbeCam")
cam_data.type = "ORTHO"
cam_data.ortho_scale = 2.0
cam = bpy.data.objects.new("ProbeCam", cam_data)
scene.collection.objects.link(cam)
scene.camera = cam

for k, m in masks.items():
    render_mask(k, m)

print("DONE")
