"""Semantic probe v3 — colour classes rendered on the first-version mesh, metre space derived
from the actual world bounds (landmarks_r1 belongs to the *hifi* mesh, not this one)."""
import json
from pathlib import Path

import bpy
import numpy as np
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = Path(r"E:\gameset\Art\TripoAssets\S39\strip\sem")
OUT.mkdir(parents=True, exist_ok=True)
TARGET_H = 1.70

for ob in list(bpy.data.objects):
    bpy.data.objects.remove(ob, do_unlink=True)
bpy.ops.import_scene.gltf(filepath=SRC)
ob = max([o for o in bpy.context.scene.objects if o.type == "MESH"], key=lambda o: len(o.data.vertices))
me = ob.data
me.calc_loop_triangles()
nface, nloop, nvert = len(me.polygons), len(me.loops), len(me.vertices)
print("FACES", nface, "LOOPS", nloop, "VERTS", nvert)

mw = np.array(ob.matrix_world, dtype=np.float64)
world = np.empty(nvert * 3, dtype=np.float32)
me.vertices.foreach_get("co", world)
world = world.reshape(nvert, 3).astype(np.float64) @ mw[:3, :3].T + mw[:3, 3]
lo, hi = world.min(axis=0), world.max(axis=0)
span = hi - lo
K = TARGET_H / span[2]
print("BOUNDS", np.round(lo, 4).tolist(), np.round(hi, 4).tolist(), "K", round(K, 6))

# metres: z from ground 0 up; x/y centred on the model's own centre
M = np.empty_like(world)
M[:, 0] = (world[:, 0] - (lo[0] + hi[0]) * 0.5) * K
M[:, 1] = (world[:, 1] - (lo[1] + hi[1]) * 0.5) * K
M[:, 2] = (world[:, 2] - lo[2]) * K
print("METRE_BOUNDS", np.round(M.min(axis=0), 3).tolist(), np.round(M.max(axis=0), 3).tolist())

# ---------- atlas ----------
img = max(bpy.data.images, key=lambda i: i.size[0] * i.size[1])
W, H = img.size
px = np.empty(W * H * 4, dtype=np.float32)
img.pixels.foreach_get(px)
px = px.reshape(H, W, 4)[..., :3]
px = np.where(px <= 0.0031308, px * 12.92, 1.055 * np.power(np.clip(px, 0, None), 1 / 2.4) - 0.055)
print("ATLAS", img.name, W, H)

uv = np.empty(nloop * 2, dtype=np.float32)
me.uv_layers.active.data.foreach_get("uv", uv)
uv = uv.reshape(nloop, 2)
tloops = np.empty(nface * 3, dtype=np.int32)
me.loop_triangles.foreach_get("loops", tloops)
tuv = uv[tloops.reshape(nface, 3)]
xi = np.clip((tuv[..., 0] * W).astype(np.int32), 0, W - 1)
yi = np.clip(((1.0 - tuv[..., 1]) * H).astype(np.int32), 0, H - 1)
fcol = px[yi, xi, :].mean(axis=1)

r, g, b = fcol[:, 0], fcol[:, 1], fcol[:, 2]
mx, mn = fcol.max(axis=1), fcol.min(axis=1)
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
cls[val < 0.32] = 3
skin = (hue >= 5) & (hue <= 45) & (sat > 0.06) & (sat <= 0.38) & (val > 0.50)
cls[skin] = 4
cls[((hue > 330) | (hue < 25)) & (sat > 0.35) & (val > 0.25)] = 0
cls[(hue >= 80) & (hue <= 170) & (sat > 0.25)] = 1
cls[(hue >= 25) & (hue <= 70) & (sat > 0.28) & (val > 0.3)] = 2
cls[(val > 0.80) & ~skin] = 5
print("CLASS", json.dumps({f"{i}_{NAMES[i]}": int((cls == i).sum()) for i in range(7)}))

fcen = np.empty(nface * 3, dtype=np.float32)
me.polygons.foreach_get("center", fcen)
MW = fcen.reshape(nface, 3).astype(np.float64) @ mw[:3, :3].T + mw[:3, 3]
MC = np.empty_like(MW)
MC[:, 0] = (MW[:, 0] - (lo[0] + hi[0]) * 0.5) * K
MC[:, 1] = (MW[:, 1] - (lo[1] + hi[1]) * 0.5) * K
MC[:, 2] = (MW[:, 2] - lo[2]) * K
z = MC[:, 2]
print("Z_HIST", json.dumps({f"{t:.1f}": int(((z >= t) & (z < t + 0.1)).sum()) for t in np.arange(0.0, 1.8, 0.1)}))

loop_total = np.empty(nface, dtype=np.int32)
me.polygons.foreach_get("loop_total", loop_total)
loop_face = np.repeat(np.arange(nface), loop_total)
loop_vert = np.empty(nloop, dtype=np.int32)
me.loops.foreach_get("vertex_index", loop_vert)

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
target = Vector((0.0, 0.0, 0.88))


def render_mask(name, face_mask, cam_locs=(("f", (0.0, -3.0, 0.88)), ("b", (0.0, 3.0, 0.88)))):
    sel_loops = face_mask[loop_face]
    vmask = np.zeros(nvert, dtype=bool)
    vmask[loop_vert[sel_loops]] = True
    rgba = np.where(vmask[:, None], np.array([1.0, 0.12, 0.12, 1.0]),
                    np.array([0.58, 0.58, 0.58, 1.0])).astype(np.float32)
    attr = me.color_attributes.get("Probe")
    if attr is None:
        attr = me.color_attributes.new(name="Probe", type="FLOAT_COLOR", domain="POINT")
    attr.data.foreach_set("color", rgba.reshape(-1))
    me.color_attributes.active_color = attr
    for vn, loc in cam_locs:
        cam.location = Vector(loc)
        cam.rotation_euler = (target - cam.location).to_track_quat("-Z", "Y").to_euler()
        scene.render.filepath = str(OUT / f"v3_{name}_{vn}.png")
        bpy.ops.render.render(write_still=True)
    print("RENDER", name, "faces", int(face_mask.sum()), "verts", int(vmask.sum()))


render_mask("light", cls == 5)
render_mask("mid", cls == 6)
render_mask("skin", cls == 4)
render_mask("dark", cls == 3)
render_mask("light_mid", np.isin(cls, [5, 6]))
render_mask("notdark", cls != 3)
print("DONE")
