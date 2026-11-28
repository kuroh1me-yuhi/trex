"""E5 experiment: decide the normal-map green convention WITHOUT the bump map.

A tangent-space normal map baked from a single-valued height field is integrable:
with p = -dh/du and q = -dh/dv, the normal is (p, q, 1)/|.|, so

    d/du ( q )  ==  d/dv ( p )        i.e.  curl(p, q) == 0

Flipping the green channel turns q into -q and the curl becomes 2*d/du(q) instead of ~0,
so the convention can be read off the map itself: whichever of {as-shipped, G flipped}
has the smaller residual curl is the one that describes a real height field.

This is orientation independent (it never needs to know which way row 0 points) and it is
independent of the bump map, which is what makes it a useful second opinion for the S52
scans: their bump is a smoothed displacement, and the earlier G-vs-bump correlation was
noise-dominated for 36 of 41 assets.

Caveat that is reported, not hidden: a normal map with genuine undercuts (a baked high-poly
rock with overhangs) is not perfectly integrable, so the test reports the margin rather than
just the winner. A margin near zero means "no opinion".

Run:
  python Tools/art/_e5_integrability.py [--size 1024] [--limit 41]
"""
import argparse
import glob
import json
import os

import numpy as np
from PIL import Image, ImageFilter

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
INDEX = os.path.join(ROOT, "ArtStaging", "S52_Props", "index.json")
OUT = os.path.join(ROOT, "build", "e5", "integrability_s52.json")


def load_normal(path, size):
    with Image.open(path) as img:
        img.draft("RGB", (size, size))
        img = img.convert("RGB").resize((size, size), Image.BILINEAR)
        img = img.filter(ImageFilter.GaussianBlur(1.0))
        return np.asarray(img, np.float32) / 255.0


def curl_energy(n):
    """Residual of a height-field interpretation, for the map as shipped and G-flipped."""
    r = n[:, :, 0] - 0.5
    g = n[:, :, 1] - 0.5
    b = n[:, :, 2]
    nz = np.maximum(b, 1e-3)
    p = -r / nz          # p = -dh/du
    q = -g / nz          # q = -dh/dv   (DirectX reading)
    dqu = np.gradient(q, axis=1)
    dpv = np.gradient(p, axis=0)
    resid_dx = float(np.mean((dqu - dpv) ** 2))
    # G flipped: q -> -q
    resid_gl = float(np.mean((-dqu - dpv) ** 2))
    scale = float(np.mean(dqu ** 2) + np.mean(dpv ** 2) + 1e-12)
    return resid_dx, resid_gl, scale


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--size", type=int, default=1024)
    parser.add_argument("--limit", type=int, default=0)
    parser.add_argument("--glob", default="")
    args = parser.parse_args()

    items = json.load(open(INDEX, encoding="utf-8"))
    if args.limit:
        items = items[: args.limit]
    if args.glob:
        paths = sorted(glob.glob(args.glob))
        items = [{"slug": os.path.splitext(os.path.basename(p))[0], "normal": p} for p in paths]

    rows = {}
    votes = {"dx": 0, "gl": 0, "none": 0}
    for item in items:
        path = item.get("normal")
        if not path or not os.path.isfile(path):
            rows[item["slug"]] = {"error": "normal missing"}
            continue
        n = load_normal(path, args.size)
        resid_dx, resid_gl, scale = curl_energy(n)
        better = "dx" if resid_dx < resid_gl else "gl"
        margin = (resid_gl - resid_dx) / (abs(resid_gl) + abs(resid_dx) + 1e-12)
        if abs(margin) < 0.02:
            better = "none"
        votes[better] += 1
        rows[item["slug"]] = {"resid_as_shipped_dx": resid_dx, "resid_g_flipped_gl": resid_gl,
                              "margin": round(margin, 5), "better": better,
                              "energy": scale}
        print("%-58s dx=%.3e gl=%.3e margin=%+.3f %s"
              % (item["slug"], resid_dx, resid_gl, margin, better))
    total = sum(votes.values())
    print("\nvotes:", votes, "of", total)
    payload = {"votes": votes, "assets": rows, "size": args.size}
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    json.dump(payload, open(OUT, "w", encoding="utf-8"), indent=1)
    print("wrote", OUT)


if __name__ == "__main__":
    main()
