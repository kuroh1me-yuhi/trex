"""S39h step 3: measure the two arm axes from the saved hifi vertices (no Blender).

Frame (verified by renders): +X = character forward, +Y = character LEFT,
Z up, feet at z=0, scaled to 1.70 m.  For each height slice we take the
vertices lying lateral to the torso (|y| > 0.10) and report their centroid
in y/x, which traces the arm centre-lines.  Output: arm_axis.json.
"""

import json
import os

import numpy as np

WORK = r"E:\gameset\Art\TripoAssets\S39\final\work"
co = np.load(os.path.join(WORK, "hifi_verts.npy")).astype(np.float64)
x, y, z = co[:, 0], co[:, 1], co[:, 2]

out = {"left_plus_y": [], "right_minus_y": []}
for zc in np.arange(1.00, 1.78, 0.04):
    band = np.abs(z - zc) < 0.02
    for key, side in (("left_plus_y", y > 0.10), ("right_minus_y", y < -0.10)):
        sel = band & side & (np.abs(x) < 0.45)
        if sel.sum() < 30:
            out[key].append({"z": round(float(zc), 3), "n": int(sel.sum())})
            continue
        ys = y[sel]
        xs = x[sel]
        out[key].append({
            "z": round(float(zc), 3),
            "n": int(sel.sum()),
            "y_c": round(float(ys.mean()), 3),
            "y_min": round(float(ys.min()), 3),
            "y_max": round(float(ys.max()), 3),
            "x_c": round(float(xs.mean()), 3),
            "x_min": round(float(xs.min()), 3),
            "x_max": round(float(xs.max()), 3),
        })
        print(key, out[key][-1], flush=True)

with open(os.path.join(WORK, "arm_axis.json"), "w", encoding="utf-8") as fh:
    json.dump(out, fh, indent=2)
print("DONE", flush=True)
