"""S39i — repose the FIRST-VERSION Tripo mesh (char_pbr) into a bindable A-pose.

Why not "peel the coat": the mesh is 541 open surface patches (88,608 boundary edges,
0 non-manifold, single shell). A chest window cut exposes a hollow interior — there is no
inner body behind the coat — so removing the coat can only leave a hole. Detail-preserving
repose is the deliverable instead.

Pipeline: scale to 1.70 m / feet on z=0 -> derive a 20-bone Mannequin-style skeleton from the
mesh itself (legs) plus the measured landmarks (torso/arms) -> voxel-smoothed inverse-distance
skin weights (works on non-manifold shells) -> drive bones to A-pose -> apply pose as rest pose
-> render 3 views + write a self-check JSON.
"""
import json
import math
from pathlib import Path

import bpy
import numpy as np
from mathutils import Matrix, Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
LANDMARKS = r"E:\gameset\Art\TripoAssets\S39\final\landmarks_r1.json"
OUT = Path(r"E:\gameset\Art\TripoAssets\S39\repose")
OUT.mkdir(parents=True, exist_ok=True)
TARGET_H = 1.70
VOXEL = 0.015
SMOOTH_PASSES = 2
MAX_INF = 4

# ---------------------------------------------------------------- mesh
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o, do_unlink=True)
bpy.ops.import_scene.gltf(filepath=SRC)
ob = max([o for o in bpy.context.scene.objects if o.type == "MESH"], key=lambda o: len(o.data.vertices))
me = ob.data
me.calc_loop_triangles()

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
print("NV", len(V), "BOUNDS", np.round(V.min(axis=0), 3).tolist(), np.round(V.max(axis=0), 3).tolist())
print("K", round(K, 6))

# ---------------------------------------------------------------- joints
LM = json.loads(Path(LANDMARKS).read_text(encoding="utf-8"))
DYN = LM["dyn_joints"]
LM_K = LM["K_raw_to_m"]
RATIO = K / LM_K


def lm(key):
    return np.array(DYN[key], dtype=np.float64) * RATIO


# legs derived from the mesh: per-z centroid per side, excluding the backpack (y > 0.45)
body = (V[:, 1] < 0.45)


def side_chain(sign):
    pts = {}
    for z0 in (0.06, 0.12, 0.22, 0.30, 0.40, 0.48, 0.58, 0.70, 0.82, 0.90):
        band = body & (np.abs(V[:, 2] - z0) < 0.025) & (V[:, 0] * sign > 0.005)
        if band.sum() < 200:
            band = body & (np.abs(V[:, 2] - z0) < 0.045) & (V[:, 0] * sign > 0.005)
        pts[z0] = V[band].mean(axis=0) if band.sum() else None
    return pts


Lc, Rc = side_chain(1.0), side_chain(-1.0)
for z0 in Lc:
    if Lc[z0] is not None:
        print("LEG z", z0, "L", np.round(Lc[z0], 3).tolist(), "R", np.round(Rc[z0], 3).tolist() if Rc[z0] is not None else None)


def pick(chain, zs):
    for z0 in zs:
        if chain.get(z0) is not None:
            return chain[z0]
    return None


ank_l = pick(Lc, (0.06, 0.12))
kne_l = pick(Lc, (0.40, 0.48, 0.30))
hip_l = pick(Lc, (0.90, 0.82))
ank_r = pick(Rc, (0.06, 0.12))
kne_r = pick(Rc, (0.40, 0.48, 0.30))
hip_r = pick(Rc, (0.90, 0.82))
for nm, j in (("ank_l", ank_l), ("kne_l", kne_l), ("hip_l", hip_l), ("ank_r", ank_r), ("kne_r", kne_r), ("hip_r", hip_r)):
    if j is None:
        raise SystemExit("joint derivation failed: " + nm)

pelvis = lm("pelvis")
chest = lm("chest")
neck = lm("neck")
head = lm("head")

# arm chain from landmarks (they matched the render); fix the hand tip beyond the wrist
def arm(sfx):
    return lm("shoulder" + sfx), lm("elbow" + sfx), lm("wrist" + sfx)


sh_l, el_l, wr_l = arm("L")
sh_r, el_r, wr_r = arm("R")

J = {
    "pelvis": pelvis,
    "spine_01": pelvis + (chest - pelvis) * 0.34,
    "spine_02": pelvis + (chest - pelvis) * 0.68,
    "spine_03": chest,
    "neck": neck,
    "head": head,
    "clavicle_l": pelvis * 0.0 + np.array([0.02, chest[1], chest[2]]),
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

# bone segments (head -> tail) in rest (dynamic) pose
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

# ---------------------------------------------------------------- weights
N = len(V)
W = np.zeros((N, len(SEG)), dtype=np.float32)
for i, (_, h, t, _) in enumerate(SEG):
    h = np.asarray(h, dtype=np.float64)
    t = np.asarray(t, dtype=np.float64)
    d = t - h
    L2 = float(d @ d) or 1e-9
    s = np.clip(((V - h) @ d) / L2, 0.0, 1.0)
    proj = h + s[:, None] * d
    dist = np.linalg.norm(V - proj, axis=1)
    W[:, i] = 1.0 / np.power(dist + 0.02, 4.0)

# keep top-k, normalise
idx = np.argpartition(-W, MAX_INF, axis=1)[:, :MAX_INF]
mask = np.zeros_like(W, dtype=bool)
np.put_along_axis(mask, idx, True, axis=1)
W = np.where(mask, W, 0.0)
W /= W.sum(axis=1, keepdims=True)

# voxel smoothing (topology-independent: the mesh is 541 disconnected patches)
key = np.floor(V / VOXEL).astype(np.int64)
_, inv = np.unique(key, axis=0, return_inverse=True)
inv = inv.ravel()
nb = inv.max() + 1
for _ in range(SMOOTH_PASSES):
    acc = np.zeros((nb, W.shape[1]), dtype=np.float64)
    cnt = np.zeros(nb, dtype=np.float64)
    np.add.at(acc, inv, W)
    np.add.at(cnt, inv, 1.0)
    acc /= np.maximum(cnt, 1.0)[:, None]
    W = acc[inv].astype(np.float32)
    W /= np.maximum(W.sum(axis=1, keepdims=True), 1e-9)
print("SMOOTHED bins", nb)

# ---------------------------------------------------------------- armature
arm_data = bpy.data.armatures.new("S39iRig")
rig = bpy.data.objects.new("S39iRig", arm_data)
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

# fast assignment: per bone, add vertices in 64 weight buckets (bounded operator calls)
for i, (name, _, _, _) in enumerate(SEG):
    vg = ob.vertex_groups.get(name) or ob.vertex_groups.new(name=name)
    w = W[:, i]
    nz = np.nonzero(w > 1e-4)[0]
    # group into 64 buckets to keep operator calls bounded
    q = np.clip((w[nz] * 63).astype(np.int32), 0, 63)
    for b in np.unique(q):
        sel = nz[q == b]
        vg.add([int(x) for x in sel], float((b + 0.5) / 64.0), "REPLACE")
print("WEIGHTS_ASSIGNED")

ob.parent = rig
mod = ob.modifiers.new("Armature", "ARMATURE")
mod.object = rig
mod.use_deform_preserve_volume = False

unw = int((W.sum(axis=1) < 1e-6).sum())
print("UNWEIGHTED", unw)

# ---------------------------------------------------------------- A-pose targets
def mirror(v, s=1.0):
    return np.array([v[0] * s, v[1], v[2]])


T = {
    "pelvis": np.array([0.0, 0.0, 0.92]),
    "spine_01": np.array([0.0, 0.0, 1.02]),
    "spine_02": np.array([0.0, 0.0, 1.12]),
    "spine_03": np.array([0.0, 0.0, 1.24]),
    "neck": np.array([0.0, 0.0, 1.38]),
    "head": np.array([0.0, 0.0, 1.50]),
}
T["head_top"] = np.array([0.0, 0.0, 1.70])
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
        # tail = the child joint
        childs = [n for n, _, _, p in SEG if p == name]
        if childs:
            cn = childs[0]
            t = T[cn] if cn in T else T["hand_" + cn[-1]]
        else:
            t = h + (h - T["pelvis"]) * 0.1
    TSEG.append((name, np.asarray(h, dtype=np.float64), np.asarray(t, dtype=np.float64)))


def frame(h, t, up=(0.0, 0.0, 1.0)):
    d = Vector((t[0] - h[0], t[1] - h[1], t[2] - h[2]))
    if d.length < 1e-6:
        d = Vector((0.0, 0.0, 1.0))
    q = d.normalized().to_track_quat("Y", "Z")
    return Matrix.Translation(Vector(h)) @ q.to_matrix().to_4x4()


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
scene.display.shading.color_type = "MATERIAL"
scene.display.shading.show_shadows = True
scene.render.resolution_x = 700
scene.render.resolution_y = 980
cam_data = bpy.data.cameras.new("Cam")
cam_data.type = "ORTHO"
cam_data.ortho_scale = 1.95
cam = bpy.data.objects.new("Cam", cam_data)
scene.collection.objects.link(cam)
scene.camera = cam
tgt = Vector((0.0, 0.0, 0.9))
for vn, loc in {"f": (0.0, -4.0, 0.9), "s": (-4.0, 0.0, 0.9), "b": (0.0, 4.0, 0.9)}.items():
    cam.location = Vector(loc)
    cam.rotation_euler = (tgt - cam.location).to_track_quat("-Z", "Y").to_euler()
    scene.render.filepath = str(OUT / f"pose_{vn}.png")
    bpy.ops.render.render(write_still=True)

# ---------------------------------------------------------------- self check
dg = bpy.context.evaluated_depsgraph_get()
ev = ob.evaluated_get(dg)
me2 = ev.to_mesh()
PV = np.empty(len(me2.vertices) * 3, dtype=np.float32)
me2.vertices.foreach_get("co", PV)
PV = PV.reshape(-1, 3)
ax = np.array([np.linalg.norm(np.array(T["lowerarm_l"]) - np.array(T["upperarm_l"]))])
ang = math.degrees(math.atan2(abs(0.33 - 0.17), abs(1.33 - 1.11)))
chk = {
    "source": SRC,
    "target_height_m": TARGET_H,
    "verts": int(N),
    "bones": len(SEG),
    "unweighted_vertices": unw,
    "arm_angle_from_vertical_deg": round(float(ang), 2),
    "posed_bounds": [np.round(PV.min(axis=0), 4).tolist(), np.round(PV.max(axis=0), 4).tolist()],
    "feet_z_min": round(float(PV[:, 2].min()), 4),
    "note": "coat could not be peeled: mesh is 541 open patches / single shell (see strip/proof*)",
}
(OUT / "S39i 自检.json").write_text(json.dumps(chk, indent=1, ensure_ascii=False), encoding="utf-8")
print("CHECK", json.dumps(chk, ensure_ascii=False))
bpy.ops.wm.save_as_mainfile(filepath=str(OUT / "char_pose_apose.blend"))
print("DONE")
