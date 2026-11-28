"""S39g Gate1 round 1: per-bone rigid blend (LBS-style) from the dynamic-pose hi-poly to an A-pose.

Units: everything is converted to metres first (raw * K, z shifted so feet sit at z=0).
Dynamic joints: arms set by hand from grid renders; legs measured numerically (2-means per z band).
Target joints: A-pose lateral/height values measured from A-pose front.png silhouette rows.
Character faces +X, left = +Y, right = -Y, up = +Z.
Weights: Gaussian in distance to each bone segment (dynamic pose), normalised per vertex.
Deformation per bone: x -> R_i (x - a_i) + t_i, rotation aligns dynamic bone direction to target direction.
"""

import json
import math
import os

import bpy
import numpy as np
from mathutils import Matrix, Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\hifi\char_hifi_raw.decoded-ca3b5976d85c.glb"
FINAL = r"E:\gameset\Art\TripoAssets\S39\final"
RENDERS = os.path.join(FINAL, "renders")
K = 1.70 / 0.9792
ZOFF = 0.4892

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=SRC)
meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
assert len(meshes) == 1, "expected single mesh"
obj = meshes[0]
mw = obj.matrix_world.copy()
for v in obj.data.vertices:
    p = mw @ v.co
    v.co = Vector((p.x * K, p.y * K, (p.z + ZOFF) * K))
obj.matrix_world = Matrix.Identity(4)
n = len(obj.data.vertices)
V = np.empty(n * 3, dtype=np.float64)
obj.data.vertices.foreach_get("co", V)
V = V.reshape(-1, 3)
print("[S39G-06] verts %d bounds lo %s hi %s" % (n, V.min(0).round(3), V.max(0).round(3)), flush=True)


def kmeans2(pts, iters=20):
    c = np.stack([pts[pts[:, 0].argmin()], pts[pts[:, 0].argmax()]])
    for _ in range(iters):
        d = ((pts[:, None, :] - c[None]) ** 2).sum(-1)
        lab = d.argmin(1)
        for k in (0, 1):
            if (lab == k).any():
                c[k] = pts[lab == k].mean(0)
    return c


def band_centroid(z0, z1, leg_sign=None):
    sel = (V[:, 2] >= z0) & (V[:, 2] <= z1) & (V[:, 1] > -0.6)
    pts = V[sel][:, :2]
    if len(pts) < 50:
        return None
    sub = pts[np.random.default_rng(1).choice(len(pts), min(len(pts), 60000), replace=False)]
    c = kmeans2(sub)
    # sort legs by X: larger X = forward leg
    order = np.argsort(-c[:, 0])
    return c[order]


# Legs: cluster each band, record front (larger X) leg centroid positions.
leg_bands = {"hip": (0.80, 0.86), "knee": (0.42, 0.50), "ankle": (0.18, 0.24), "toe": (0.02, 0.06)}
legs = {}
for name, (z0, z1) in leg_bands.items():
    c = band_centroid(z0, z1)
    if c is None:
        raise RuntimeError("leg band failed " + name)
    legs[name] = c
    print("[S39G-06] leg band %s centroids (x,y): %s" % (name, c.round(3).tolist()), flush=True)

# Side assignment: left = +Y. Use the knee band: the leg with larger Y is left.
knee = legs["knee"]
fwd_is_left = knee[0][1] > knee[1][1]
idx_left = 0 if fwd_is_left else 1
idx_right = 1 - idx_left

def leg_joints(idx):
    out = {}
    for name in ("hip", "knee", "ankle"):
        x, y = legs[name][idx]
        z = {"hip": 0.88, "knee": 0.46, "ankle": 0.21}[name]
        out[name] = (float(x), float(y), z)
    return out

legL = leg_joints(idx_left)
legR = leg_joints(idx_right)

# Dynamic joints (metres) for the non-leg body. Arms from grid renders.
D = {
    "pelvis": (0.00, 0.00, 0.88),
    "chest": (0.02, 0.00, 1.20),
    "neck": (0.03, 0.00, 1.40),
    "head": (0.05, 0.00, 1.53),
    "shoulderL": (0.06, 0.15, 1.34),
    "elbowL": (0.26, 0.16, 1.50),
    "wristL": (0.28, 0.04, 1.63),
    "handL": (0.27, 0.02, 1.69),
    "shoulderR": (0.04, -0.15, 1.34),
    "elbowR": (0.08, -0.24, 1.16),
    "wristR": (0.12, -0.28, 1.12),
    "handR": (0.12, -0.30, 1.10),
}
for side, leg in (("L", legL), ("R", legR)):
    D["hip" + side] = leg["hip"]
    D["knee" + side] = leg["knee"]
    D["ankle" + side] = leg["ankle"]

# A-pose target joints (metres). Symmetric in lateral Y from front.png silhouette rows.
T = {
    "pelvis": (0.00, 0.00, 0.92),
    "chest": (0.00, 0.00, 1.20),
    "neck": (0.00, 0.00, 1.40),
    "head": (0.00, 0.00, 1.55),
    "shoulderL": (0.00, 0.18, 1.36),
    "elbowL": (0.00, 0.36, 1.16),
    "wristL": (0.00, 0.44, 1.03),
    "handL": (0.00, 0.52, 0.99),
    "shoulderR": (0.00, -0.18, 1.36),
    "elbowR": (0.00, -0.36, 1.16),
    "wristR": (0.00, -0.44, 1.03),
    "handR": (0.00, -0.52, 0.99),
    "hipL": (0.00, 0.10, 0.90),
    "kneeL": (0.00, 0.11, 0.48),
    "ankleL": (0.00, 0.10, 0.09),
    "hipR": (0.00, -0.10, 0.90),
    "kneeR": (0.00, -0.11, 0.48),
    "ankleR": (0.00, -0.10, 0.09),
}

BONES = [
    # name, dyn head, dyn tail, tgt head, tgt tail, sigma
    ("spine_01", "pelvis", "chest", 0.11),
    ("spine_02", "chest", "neck", 0.10),
    ("head", "neck", "head", 0.12),
    ("clavicle_l", "chest", "shoulderL", 0.07),
    ("upperarm_l", "shoulderL", "elbowL", 0.08),
    ("lowerarm_l", "elbowL", "wristL", 0.07),
    ("hand_l", "wristL", "handL", 0.07),
    ("clavicle_r", "chest", "shoulderR", 0.07),
    ("upperarm_r", "shoulderR", "elbowR", 0.08),
    ("lowerarm_r", "elbowR", "wristR", 0.07),
    ("hand_r", "wristR", "handR", 0.07),
    ("thigh_l", "hipL", "kneeL", 0.10),
    ("calf_l", "kneeL", "ankleL", 0.08),
    ("thigh_r", "hipR", "kneeR", 0.10),
    ("calf_r", "kneeR", "ankleR", 0.08),
]
# Map dynamic joint keys (hipL etc.) -> D dict keys
def dyn(key):
    return D[key] if key in D else D[{"hipL": "hipL", "hipR": "hipR"}.get(key, key)]

# shoulder/elbow keys in D are "shoulderL" etc.; hip/knee/ankle use suffix L/R
def tgt(key):
    return T[key]


def rot_between(u, v):
    u = u / np.linalg.norm(u)
    v = v / np.linalg.norm(v)
    c = float(np.clip(np.dot(u, v), -1.0, 1.0))
    if c > 0.999999:
        return np.eye(3)
    if c < -0.999999:
        perp = np.array([1.0, 0, 0]) if abs(u[0]) < 0.9 else np.array([0, 1.0, 0])
        axis = np.cross(u, perp)
        axis /= np.linalg.norm(axis)
        return 2.0 * np.outer(axis, axis) - np.eye(3)
    axis = np.cross(u, v)
    s = np.linalg.norm(axis)
    axis = axis / s
    ang = math.acos(c)
    K_ = np.array([[0, -axis[2], axis[1]], [axis[2], 0, -axis[0]], [-axis[1], axis[0], 0]])
    return np.eye(3) + math.sin(ang) * K_ + (1 - math.cos(ang)) * (K_ @ K_)


def seg_dist(P, a, b):
    ab = b - a
    t = np.clip(((P - a) @ ab) / max(float(ab @ ab), 1e-9), 0.0, 1.0)
    proj = a + t[:, None] * ab
    return np.linalg.norm(P - proj, axis=1)


logw = []
xforms = []
names = []
for name, dh, dt, sig in BONES:
    a_dyn = np.array(D[dh], dtype=np.float64) if dh in D else np.array(D[dh])
    b_dyn = np.array(D[dt], dtype=np.float64)
    # target keys: for legs and arms tgt uses T; dyn for hip/knee/ankle uses D with suffix
    a_t = np.array(T[dh] if dh in T else T[dh], dtype=np.float64)
    b_t = np.array(T[dt], dtype=np.float64)
    R = rot_between(b_dyn - a_dyn, b_t - a_t)
    names.append(name)
    xforms.append((R, a_dyn, a_t))
    d = seg_dist(V, a_dyn, b_dyn)
    logw.append(-0.5 * (d / sig) ** 2)
logw = np.stack(logw, 1)
logw -= logw.max(1, keepdims=True)
W = np.exp(logw)
W /= W.sum(1, keepdims=True)

out = np.zeros_like(V)
for k, (R, a_d, a_t) in enumerate(xforms):
    moved = (V - a_d) @ R.T + a_t
    out += W[:, k:k + 1] * moved

obj.data.vertices.foreach_set("co", out.reshape(-1))
obj.data.update()
print("[S39G-06] deformed bounds lo %s hi %s" % (out.min(0).round(3), out.max(0).round(3)), flush=True)

# Metrics for the gate.
feet = out[out[:, 2] < 0.04]
report = {
    "K_raw_to_m": K,
    "legs_left_is_front": bool(fwd_is_left),
    "dyn_joints": D,
    "tgt_joints": T,
    "bounds_lo": out.min(0).round(4).tolist(),
    "bounds_hi": out.max(0).round(4).tolist(),
    "feet_min_z": float(out[:, 2].min()),
    "sole_vertices_below_0p04": int(len(feet)),
    "bone_order": names,
}
with open(os.path.join(FINAL, "landmarks_r1.json"), "w", encoding="utf-8") as fh:
    json.dump(report, fh, indent=2)

# Render three checks: face (+X), profile (-Y), back (-X).
scene = bpy.context.scene
scene.render.engine = "BLENDER_EEVEE_NEXT"
scene.render.resolution_x = 900
scene.render.resolution_y = 1200
scene.render.image_settings.file_format = "PNG"
scene.view_settings.look = "AgX - Medium High Contrast"
scene.eevee.taa_render_samples = 16
world = bpy.data.worlds.new("W")
world.use_nodes = True
world.node_tree.nodes["Background"].inputs["Color"].default_value = (1, 1, 1, 1)
scene.world = world
sun = bpy.data.lights.new("Sun", "SUN")
sun.energy = 3.0
sl = bpy.data.objects.new("Sun", sun)
scene.collection.objects.link(sl)
sl.rotation_euler = (0.6, 0.0, 0.5)
cam_data = bpy.data.cameras.new("Cam")
cam_data.type = "ORTHO"
cam_data.ortho_scale = 2.0
cam = bpy.data.objects.new("Cam", cam_data)
scene.collection.objects.link(cam)
scene.camera = cam
centre = Vector((0.0, 0.0, 0.85))
for name, off in (("face", (1, 0, 0)), ("profile", (0, -1, 0)), ("back", (-1, 0, 0))):
    cam.location = centre + Vector(off) * 4.0
    cam.rotation_euler = (centre - cam.location).to_track_quat("-Z", "Y").to_euler()
    scene.render.filepath = os.path.join(RENDERS, "lbs_r1_%s.png" % name)
    bpy.ops.render.render(write_still=True)
    print("[S39G-06] rendered lbs_r1_%s" % name, flush=True)

bpy.ops.wm.save_as_mainfile(filepath=os.path.join(FINAL, "char_pose_lbs_r1.blend"))
print("[S39G-06] DONE", flush=True)
