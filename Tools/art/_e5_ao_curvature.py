"""E5: decide the normal green convention from the baked AO (the third, independent opinion).

The ORM staged for these props carries AO in R. AO was baked from the high-poly geometry, so it
is ground truth about where the surface is concave (dark AO = crevice), and it says nothing
about the normal map's channel order. A tangent-space normal field implies a shape curvature

    p = -R'/Nz,  q = -G'/Nz          (R' = R-0.5, G' = G-0.5)
    C  = -(dp/du + dq/dv)            > 0 in a pit / crevice

so the correct convention is the one whose C is POSITIVE where the AO is DARK. Flipping the
green channel replaces q by -q and therefore C by -(dp/du - dq/dv), a different field: whichever
of the two correlates better with (1-AO) is the convention the map was baked with.

This test never looks at the bump map, so it is independent of the two weaker statistics in
_detect_normal_convention_s52.py and _e5_integrability.py (both of which came out inconclusive:
the bump is a smoothed displacement and the normal is baked from the high-poly, so their
mid-frequency gradients barely agree).

Run:
  python Tools/art/_e5_ao_curvature.py [--size 1024]
Writes build/e5/ao_curvature_s52.json
"""
import argparse
import json
import os

import numpy as np
from PIL import Image, ImageFilter

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
INDEX = os.path.join(ROOT, "ArtStaging", "S52_Props", "index.json")
OUT = os.path.join(ROOT, "build", "e5", "ao_curvature_s52.json")


def load(path, size, band, blur=1.0):
    with Image.open(path) as img:
        img.draft("RGB", (size, size))
        img = img.convert("RGB").resize((size, size), Image.BILINEAR)
        if band:
            low = img.filter(ImageFilter.GaussianBlur(band))
            img = Image.fromarray(np.clip(
                np.asarray(img, np.float32) - np.asarray(low, np.float32) + 128.0, 0, 255
            ).astype(np.uint8))
        if blur:
            img = img.filter(ImageFilter.GaussianBlur(blur))
        return np.asarray(img, np.float32) / 255.0


def corr(a, b):
    a = a - a.mean()
    b = b - b.mean()
    d = float(np.linalg.norm(a) * np.linalg.norm(b))
    return 0.0 if d < 1e-9 else float(np.sum(a * b) / d)


def measure(normal_path, orm_path, size):
    n = load(normal_path, size, band=0)
    o = load(orm_path, size, band=0)
    r = n[:, :, 0] - 0.5
    g = n[:, :, 1] - 0.5
    nz = np.maximum(n[:, :, 2], 0.15)          # 8-bit maps clip z hard; clamp instead of blow up
    p = -r / nz
    q = -g / nz
    dpdu = np.gradient(p, axis=1)
    dqdv = np.gradient(q, axis=0)
    c_dx = -(dpdu + dqdv)                      # directx reading (G as shipped)
    c_gl = -(dpdu - dqdv)                      # green flipped
    dark = 1.0 - o[:, :, 0]                    # AO: 1 = fully open, so dark = crevice
    return {
        "corr_dx": corr(c_dx, dark),
        "corr_gl": corr(c_gl, dark),
        "ao_mean": float(o[:, :, 0].mean()),
        "orm_b_mean": float(o[:, :, 2].mean()),
        "orm_g_mean": float(o[:, :, 1].mean()),
    }


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--size", type=int, default=1024)
    args = parser.parse_args()
    items = json.load(open(INDEX, encoding="utf-8"))
    prepared = json.load(open(os.path.join(ROOT, "build", "e5", "prepared.json"), encoding="utf-8"))
    rows = {}
    votes = {"dx": 0, "gl": 0, "tie": 0}
    weight = {"dx": 0.0, "gl": 0.0}
    for item in items:
        short = item["slug"].rsplit("_", 1)[0]
        prep = prepared.get(short) or {}
        normal = (prep.get("normal") or {}).get("dest")
        orm = (prep.get("orm") or {}).get("dest")
        if not normal or not orm or not os.path.isfile(normal) or not os.path.isfile(orm):
            rows[short] = {"error": "derived normal/orm missing"}
            continue
        row = measure(normal, orm, args.size)
        margin = row["corr_dx"] - row["corr_gl"]
        better = "dx" if margin > 0.002 else ("gl" if margin < -0.002 else "tie")
        row["margin"] = round(margin, 5)
        row["better"] = better
        rows[short] = row
        votes[better] += 1
        if better in weight:
            weight[better] += abs(margin)
        print("%-58s dx=%+.4f gl=%+.4f margin=%+.4f %s"
              % (short, row["corr_dx"], row["corr_gl"], margin, better))
    decided = "dx" if weight["dx"] > weight["gl"] else "gl"
    payload = {"method": "curvature -(p_u +- q_v) correlated with (1-AO)", "votes": votes,
               "weight": weight, "decided": decided, "assets": rows,
               "note": "positive correlation with dark AO means the convention reproduces "
                       "the baked crevices"}
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    json.dump(payload, open(OUT, "w", encoding="utf-8"), indent=1)
    print("\nvotes:", votes, " weight:", {k: round(v, 3) for k, v in weight.items()})
    print("=> convention =", decided, " flip_green =", decided == "gl")
    print("wrote", OUT)


if __name__ == "__main__":
    main()
