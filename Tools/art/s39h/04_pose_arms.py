"""S39h step 4: move ONLY the two arms of the hifi model to a hanging A-pose.

Torso and legs are left untouched (renders show they are already close to
upright).  Each arm is two rigid segments:
  upper arm  S->E     rotated about the shoulder S to a target direction
  forearm    E->W->H  rotated about the moved elbow E' to a target direction
A vertex inside the arm radius R gets a soft weight between "upper" and
"forearm" by comparing its distances to the two segments (blend width 4 cm),
faded out at radius R so the torso is not pulled far.

Joint positions come from landmarks_r1.json dyn_joints (verified by the
renders).  Output: hifi_posed_verts.npy + arm_pose.json.
"""

import json
import os

import numpy as np

WORK = r"E:\gameset\Art\TripoAssets\S39\final\work"
R_ARM = 0.11
BLEND = 0.04


def normalize(v):
    n = np.linalg.norm(v)
    return v / n if n > 1e-9 else v


def rot_between(a, b):
    """Rotation matrix taking direction a to direction b (Rodrigues)."""
    a = normalize(a)
    b = normalize(b)
    v = np.cross(a, b)
    c = float(np.dot(a, b))
    s = np.linalg.norm(v)
    if s < 1e-9:
        if c > 0:
            return np.eye(3)
        # 180 deg: pick any perpendicular axis
        perp = np.array([1.0, 0.0, 0.0]) if abs(a[0]) < 0.9 else np.array([0.0, 1.0, 0.0])
        axis = normalize(np.cross(a, perp))
        return 2.0 * np.outer(axis, axis) - np.eye(3)
    k = v / s
    K = np.array([[0, -k[2], k[1]], [k[2], 0, -k[0]], [-k[1], k[0], 0]])
    return np.eye(3) + s * K + (1 - c) * (K @ K)


def seg_dist(P, A, B):
    AB = B - A
    t = np.clip(((P - A) @ AB) / (AB @ AB + 1e-12), 0.0, 1.0)
    closest = A + t[:, None] * AB
    return np.linalg.norm(P - closest, axis=1)


def smoothstep(x):
    x = np.clip(x, 0.0, 1.0)
    return x * x * (3.0 - 2.0 * x)


def pose_limb(V, S, E, W, H, ua_target, fa_target):
    R1 = rot_between(E - S, ua_target)
    E2 = S + R1 @ (E - S)
    W1 = S + R1 @ (W - S)
    fa_now = W1 - E2
    if np.linalg.norm(fa_now) > 0.05:
        R2 = rot_between(fa_now, fa_target)
    else:
        R2 = np.eye(3)

    d_up = seg_dist(V, S, E)
    d_fa = np.minimum(seg_dist(V, E, W), seg_dist(V, W, H))
    d = np.minimum(d_up, d_fa)
    in_arm = d < R_ARM
    idx = np.nonzero(in_arm)[0]
    P = V[idx]
    p1 = (P - S) @ R1.T + S
    p2 = (p1 - E2) @ R2.T + E2
    f_fore = smoothstep((d_up[idx] - d_fa[idx]) / (2 * BLEND) + 0.5)
    fade = smoothstep((R_ARM - d[idx]) / 0.03)
    mix = (1 - f_fore)[:, None] * (p1 - P) + f_fore[:, None] * (p2 - P)
    out = V.copy()
    out[idx] = P + fade[:, None] * mix
    H1 = S + R1 @ (H - S)
    W2 = E2 + R2 @ (W1 - E2)
    H2 = E2 + R2 @ (H1 - E2)
    info = {
        "arm_vertices": int(len(idx)),
        "upper_angle_deg_from_vertical": round(float(np.degrees(np.arccos(-normalize(ua_target)[2]))), 2),
        "elbow_after": [round(float(v), 4) for v in E2],
        "wrist_after": [round(float(v), 4) for v in W2],
        "hand_after": [round(float(v), 4) for v in H2],
    }
    return out, info


def main():
    co = np.load(os.path.join(WORK, "hifi_verts.npy")).astype(np.float64)
    out = co.copy()

    L = dict(
        S=np.array([0.06, 0.15, 1.34]),
        E=np.array([0.26, 0.16, 1.50]),
        W=np.array([0.28, 0.04, 1.63]),
        H=np.array([0.27, 0.02, 1.69]),
    )
    R = dict(
        S=np.array([0.04, -0.15, 1.34]),
        E=np.array([0.08, -0.24, 1.16]),
        W=np.array([0.12, -0.28, 1.12]),
        H=np.array([0.12, -0.30, 1.10]),
    )
    # target A-pose: upper arm 23 deg outward from vertical, forearm nearly straight down
    ua_L = np.array([0.0, 0.40, -0.92])
    fa_L = np.array([0.0, 0.25, -0.97])
    ua_R = np.array([0.0, -0.40, -0.92])
    fa_R = np.array([0.0, -0.25, -0.97])

    out, infoL = pose_limb(out, L["S"], L["E"], L["W"], L["H"], ua_L, fa_L)
    out, infoR = pose_limb(out, R["S"], R["E"], R["W"], R["H"], ua_R, fa_R)

    disp = np.linalg.norm(out - co, axis=1)
    metrics = {
        "left_arm": infoL,
        "right_arm": infoR,
        "moved_vertices": int((disp > 1e-4).sum()),
        "max_displacement_m": round(float(disp.max()), 4),
        "mean_displacement_moved_m": round(float(disp[disp > 1e-4].mean()), 4) if (disp > 1e-4).any() else 0.0,
        "bounds_lo": [round(float(v), 4) for v in out.min(axis=0)],
        "bounds_hi": [round(float(v), 4) for v in out.max(axis=0)],
    }
    np.save(os.path.join(WORK, "hifi_posed_verts.npy"), out.astype(np.float32))
    with open(os.path.join(WORK, "arm_pose.json"), "w", encoding="utf-8") as fh:
        json.dump(metrics, fh, ensure_ascii=False, indent=2)
    print(json.dumps(metrics, ensure_ascii=False, indent=2), flush=True)


main()
