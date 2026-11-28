"""S39j — repose the FIRST-VERSION Tripo mesh with PER-ISLAND RIGID binding.

Why rigid-per-island: the mesh is 541 disconnected open patches (88,608 boundary edges,
0 non-manifold). S39i used per-vertex smooth weights -> every patch was pulled by a
different bone and the figure exploded. Binding a whole patch to one bone keeps its shape
exactly (no stretch, no tearing); the figure reads as an assembled shell mannequin.

Pipeline: scale 1.70 m / feet z=0 -> union-find vertex islands -> 20-bone Mannequin rig
(torso+arms from measured landmarks, legs derived from the mesh) ->每岛刚性 1.0 权重到
最近骨段 -> drive to A-pose -> render 3 views -> self-check JSON.
"""
import json
import math
from pathlib import Path

import bpy
import numpy as np
from mathutils import Matrix, Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
LANDMARKS = r"E:\gameset\Art\TripoAssets\S39\final\landmarks_r1.json"
OUT = Path(r"E:\gameset\Art\TripoAssets\S39\repose2")
OUT.mkdir(parents=True, exist_ok=True)
TARGET_H = 1.70

# ---------------------------------------------------------------- mesh
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o, do_unlink=True)
bpy.ops.import_scene.gltf(filepath=SRC)
ob = max([o for o in bpy.context.scene.objects if o.type == "MESH"], key=lambda o: len(o.data.vertices))
me = ob.data

co = np.empty(len(me.vertices) * 3, dtype=np.float32)
me.vertices.foreach_get("co", co)
co = co.reshape(-1, 3).astype(np.float64)
lo, hi = co.min(axis=0), co.max(axis=0)
K = TARGET_H / (hi[2] - lo[2])
ob.scale = (K, K, K)
ob.location = (0.0, 0.0, -lo[2] * K)
bpy.context.view_layer.update()
bpy.context.view_layer.objects.active = ob
bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
bpy.context.view_layer.update()

V = np.empty(len(me.vertices) * 3, dtype=np.float32)
me.vertices.foreach_get("co", V)
V = V.reshape(-1, 3).astype(np.float64)
N = len(V)
print("NV", N, "BOUNDS", np.round(V.min(axis=0), 3).tolist(), np.round(V.max(axis=0), 3).tolist())

# ---------------------------------------------------------------- islands (union-find)
E = np.empty(len(me.edges) * 2, dtype=np.int32)
me.edges.foreach_get("vertices", E)
E = E.reshape(-1, 2)
par = np.arange(N, dtype=np.int32)
par_l = par.tolist()


def find(a):
    while par_l[a] != a:
        par_l[a] = par_l[par_l[a]]
        a = par_l[a]
    return a


e0 = E[:, 0].tolist()
e1 = E[:, 1].tolist()
for a, b in zip(e0, e1):
    ra, rb = find(a), find(b)
    if ra != rb:
        par_l[rb] = ra
isl = np.array([find(i) for i in range(N)], dtype=np.int64)
_, isl = np.unique(isl, return_inverse=True)
isl = isl.ravel()
NISL = int(isl.max()) + 1
cnt = np.bincount(isl, minlength=NISL)
print("ISLANDS", NISL, "max_verts", int(cnt.max()), "below_500", int((cnt < 500).sum()))

cent = np.zeros((NISL, 3))
for k in range(3):
    cent[:, k] = np.bincount(isl, weights=V[:, k], minlength=NISL) / cnt

# ---------------------------------------------------------------- joints
LM = json.loads(Path(LANDMARKS).read_text(encoding="utf-8"))
DYN = LM["dyn_joints"]
RATIO = K / LM["K_raw_to_m"]


def lm(key):
    return np.array(DYN[key], dtype=np.float64) * RATIO


body = V[:, 1] < 0.45


def side_chain(sign):
    pts = {}
    for z0 in (0.06, 0.12, 0.22, 0.30, 0.40, 0.48, 0.58, 0.70, 0.82, 0.90):
        band = body & (np.abs(V[:, 2] - z0) < 0.025) & (V[:, 0] * sign > 0.005)
        if band.sum() < 200:
            band = body & (np.abs(V[:, 2] - z0) < 0.045) & (V[:, 0] * sign > 0.005)
        pts[z0] = V[band].mean(axis=0) if band.sum() else None
    return pts


Lc, Rc = side_chain(1.0), side_chain(-1.0)


def pick(chain, zs):
    for z0 in zs:
        if chain.get(z0) is not None:
            return chain[z0]
    return None


ank_l, kne_l, hip_l = pick(Lc, (0.06, 0.12)), pick(Lc, (0.40, 0.48, 0.30)), pick(Lc, (0.90, 0.82))
ank_r, kne_r, hip_r = pick(Rc, (0.06, 0.12)), pick(Rc, (0.40, 0.48, 0.30)), pick(Rc, (0.90, 0.82))
for nm, j in (("ank_l", ank_l), ("kne_l", kne_l), ("hip_l", hip_l), ("ank_r", ank_r), ("kne_r", kne_r), ("hip_r", hip_r)):
    if j is None:
        raise SystemExit("joint derivation failed: " + nm)

pelvis, chest, neck, head = lm("pelvis"), lm("chest"), lm("neck"), lm("head")
sh_l, el_l, wr_l = lm("shoulderL"), lm("elbowL"), lm("wristL")
sh_r, el_r, wr_r = lm("shoulderR"), lm("elbowR"), lm("wristR")

J = {
    "pelvis": pelvis,
    "spine_01": pelvis + (chest - pelvis) * 0.34,
    "spine_02": pelvis + (chest - pelvis) * 0.68,
    "spine_03": chest,
    "neck": neck,
    "head": head,
    "clavicle_l": np.array([0.02, chest[1], chest[2]]),
    "upperarm_l": sh_l, "lowerarm_l": el_l, "hand_l": wr_l,
    "clavicle_r": np.array([-0.02, chest[1], chest[2]]),
    "upperarm_r": sh_r, "lowerarm_r": el_r, "hand_r": wr_r,
    "thigh_l": hip_l, "calf_l": kne_l, "foot_l": ank_l,
    "thigh_r": hip_r, "calf_r": kne_r, "foot_r": ank_r,
}
head_top = np.array([head[0], head[1], TARGET_H])
hand_l_tip = wr_l + (wr_l - el_l) * 0.45
hand_r_tip = wr_r + (wr_r - el_r) * 0.45
toe_l = ank_l + np.array([0.0, -0.11, -0.055])
toe_r = ank_r + np.array([0.0, -0.11, -0.055])

SEG = [
    ("pelvis", J["pelvis"], J["spine_01"], None),
    ("spine_01", J["spine_01"], J["spine_02"], "pelvis"),
    ("spine_02", J["spine_02"], J["spine_03"], "spine_01"),
    ("spine_03", J["spine_03"], J["neck"], "spine_02"),
    ("neck", J["neck"], J["head"], "spine_03"),
    ("head", J["head"], head_top, "neck"),
    ("clavicle_l", J["clavicle_l"], J["upperarm_l"], "spine_03"),
    ("upperarm_l", J["upperarm_l"], J["lowerarm_l"], "clavicle_l"),
    ("lowerarm_l", J["lowerarm_l"], J["hand_l"], "upperarm_l"),
    ("hand_l", J["hand_l"], hand_l_tip, "lowerarm_l"),
    ("clavicle_r", J["clavicle_r"], J["upperarm_r"], "spine_03"),
    ("upperarm_r", J["upperarm_r"], J["lowerarm_r"], "clavicle_r"),
    ("lowerarm_r", J["lowerarm_r"], J["hand_r"], "upperarm_r"),
    ("hand_r", J["hand_r"], hand_r_tip, "lowerarm_r"),
    ("thigh_l", J["thigh_l"], J["calf_l"], "pelvis"),
    ("calf_l", J["calf_l"], J["foot_l"], "thigh_l"),
    ("foot_l", J["foot_l"], toe_l, "calf_l"),
    ("thigh_r", J["thigh_r"], J["calf_r"], "pelvis"),
    ("calf_r", J["calf_r"], J["foot_r"], "thigh_r"),
    ("foot_r", J["foot_r"], toe_r, "calf_r"),
]
print("BONES", len(SEG))

# ---------------------------------------------------------------- per-island nearest bone
D = np.zeros((NISL, len(SEG)))
for i, (_, h, t, _) in enumerate(SEG):
    h = np.asarray(h, dtype=np.float64)
    t = np.asarray(t, dtype=np.float64)
    d = t - h
    L2 = float(d @ d) or 1e-9
    s = np.clip(((cent - h) @ d) / L2, 0.0, 1.0)
    proj = h + s[:, None] * d
    D[:, i] = np.linalg.norm(cent - proj, axis=1)

best = np.argmin(D, axis=1)
print("ISLAND_BONE_COUNTS", {SEG[i][0]: int((best == i).sum()) for i in np.unique(best)})

# torso bias: islands whose centroid is inside the trunk box should not grab an arm bone
trunk = (np.abs(cent[:, 0] - pelvis[0]) < 0.22) & (cent[:, 2] > 0.75) & (cent[:, 2] < 1.45) & (cent[:, 1] < 0.25)
arm_idx = [i for i, n in enumerate(SEG) if n[0].startswith(("upperarm", "lowerarm", "hand", "clavicle"))]
for i in arm_idx:
    D[trunk, i] += 0.35
best = np.argmin(D, axis=1)

# ---------------------------------------------------------------- armature
arm_data = bpy.data.armatures.new("S39jRig")
rig = bpy.data.objects.new("S39jRig", arm_data)
bpy.context.scene.collection.objects.link(rig)
bpy.context.view_layer.objects.active = rig
bpy.ops.object.mode_set(mode="EDIT")
eb = arm_data.edit_bones
created = {}
for name, h, t, parent in SEG:
    b = eb.new(name)
    b.head = Vector(h)
    b.tail = Vector(t)
    b.use_connect = False
    if parent:
        b.parent = created[parent]
    created[name] = b
bpy.ops.object.mode_set(mode="OBJECT")

# rigid weights: every vertex of an island -> its one bone at 1.0
for i, (name, _, _, _) in enumerate(SEG):
    vg = ob.vertex_groups.get(name) or ob.vertex_groups.new(name=name)
    islands_of_bone = np.nonzero(best == i)[0]
    if len(islands_of_bone) == 0:
        continue
    sel = np.nonzero(np.isin(isl, islands_of_bone))[0]
    vg.add([int(x) for x in sel], 1.0, "REPLACE")
print("WEIGHTS_ASSIGNED")

ob.parent = rig
mod = ob.modifiers.new("Armature", "ARMATURE")
mod.object = rig

# ---------------------------------------------------------------- A-pose targets
T = {
    "pelvis": np.array([0.0, 0.0, 0.92]),
    "spine_01": np.array([0.0, 0.0, 1.02]),
    "spine_02": np.array([0.0, 0.0, 1.12]),
    "spine_03": np.array([0.0, 0.0, 1.24]),
    "neck": np.array([0.0, 0.0, 1.38]),
    "head": np.array([0.0, 0.0, 1.50]),
    "head_top": np.array([0.0, 0.0, 1.70]),
}
for s, sfx in ((1.0, "l"), (-1.0, "r")):
    T["clavicle_" + sfx] = np.array([0.03 * s, 0.0, 1.33])
    T["upperarm_" + sfx] = np.array([0.17 * s, 0.0, 1.33])
    T["lowerarm_" + sfx] = np.array([0.33 * s, 0.02, 1.11])
    T["hand_" + sfx] = np.array([0.43 * s, 0.03, 0.93])
    T["hand_tip_" + sfx] = np.array([0.46 * s, 0.03, 0.84])
    T["thigh_" + sfx] = np.array([0.10 * s, 0.0, 0.90])
    T["calf_" + sfx] = np.array([0.11 * s, 0.01, 0.49])
    T["foot_" + sfx] = np.array([0.11 * s, 0.0, 0.09])
    T["toe_" + sfx] = np.array([0.11 * s, -0.11, 0.03])

TSEG = []
for name, _, _, parent in SEG:
    if name == "pelvis":
        h, t = T["pelvis"], T["spine_01"]
    elif name == "head":
        h, t = T["head"], T["head_top"]
    elif name.startswith("hand_"):
        h, t = T["hand_" + name[-1]], T["hand_tip_" + name[-1]]
    elif name.startswith("foot_"):
        h, t = T["foot_" + name[-1]], T["toe_" + name[-1]]
    else:
        h = T[name]
        childs = [n for n, _, _, p in SEG if p == name]
        t = T[childs[0]] if childs and childs[0] in T else h + np.array([0.0, 0.0, 0.1])
    TSEG.append((name, np.asarray(h, dtype=np.float64), np.asarray(t, dtype=np.float64)))


def frame(h, t):
    d = Vector((t[0] - h[0], t[1] - h[1], t[2] - h[2]))
    if d.length < 1e-6:
        d = Vector((0.0, 0.0, 1.0))
    return Matrix.Translation(Vector(h)) @ d.normalized().to_track_quat("Y", "Z").to_matrix().to_4x4()


bpy.context.view_layer.objects.active = rig
bpy.ops.object.mode_set(mode="POSE")
for name, th, tt in TSEG:
    pb = rig.pose.bones[name]
    pb.rotation_mode = "QUATERNION"
    pb.matrix = frame(th, tt)
    bpy.context.view_layer.update()
bpy.ops.object.mode_set(mode="OBJECT")
print("POSED")

# ---------------------------------------------------------------- render
scene = bpy.context.scene
scene.render.engine = "BLENDER_WORKBENCH"
scene.display.shading.light = "STUDIO"
try:
    scene.display.shading.color_type = "TEXTURE"
except Exception:
    scene.display.shading.color_type = "MATERIAL"
scene.display.shading.show_shadows = True
scene.render.resolution_x = 700
scene.render.resolution_y = 980
cam_data = bpy.data.cameras.new("Cam")
cam_data.type = "ORTHO"
cam_data.ortho_scale = 2.05
cam = bpy.data.objects.new("Cam", cam_data)
scene.collection.objects.link(cam)
scene.camera = cam
tgt = Vector((0.0, 0.0, 0.9))
for vn, loc in {"f": (0.0, -4.0, 0.9), "s": (-4.0, 0.0, 0.9), "b": (0.0, 4.0, 0.9)}.items():
    cam.location = Vector(loc)
    cam.rotation_euler = (tgt - cam.location).to_track_quat("-Z", "Y").to_euler()
    scene.render.filepath = str(OUT / f"rigid_{vn}.png")
    bpy.ops.render.render(write_still=True)

# ---------------------------------------------------------------- self check
dg = bpy.context.evaluated_depsgraph_get()
ev = ob.evaluated_get(dg)
me2 = ev.to_mesh()
PV = np.empty(len(me2.vertices) * 3, dtype=np.float32)
me2.vertices.foreach_get("co", PV)
PV = PV.reshape(-1, 3)
ang = math.degrees(math.atan2(abs(0.33 - 0.17), abs(1.33 - 1.11)))
chk = {
    "source": SRC,
    "method": "per-island rigid binding (1.0 weight, one bone per island)",
    "target_height_m": TARGET_H,
    "verts": int(N),
    "islands": int(NISL),
    "bones": len(SEG),
    "island_bone_counts": {SEG[i][0]: int((best == i).sum()) for i in np.unique(best)},
    "arm_angle_from_vertical_deg": round(float(ang), 2),
    "posed_bounds": [np.round(PV.min(axis=0), 4).tolist(), np.round(PV.max(axis=0), 4).tolist()],
    "feet_z_min": round(float(PV[:, 2].min()), 4),
    "note": "coat not peeled: mesh is 541 open patches / single shell (see strip/proof*)",
}
(OUT / "S39j 自检.json").write_text(json.dumps(chk, indent=1, ensure_ascii=False), encoding="utf-8")
print("CHECK", json.dumps(chk, ensure_ascii=False))
bpy.ops.wm.save_as_mainfile(filepath=str(OUT / "char_pose_rigid.blend"))
print("DONE")
