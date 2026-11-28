"""E2a: detect the normal-map green convention of each S48 surface set empirically.

Why: the manifest records the source URL for PolyHaven sets (*_nor_dx -> DirectX, flip OFF)
but ambientCG ships BOTH NormalGL and NormalDX in one zip, so the URL does not say which
one the staging session kept. Guessing is visible on screen, so measure instead.

Method: a tangent normal map derived from a height field has
    G - 0.5  ~  +dH/dv   (OpenGL)   or   -dH/dv   (DirectX)
So correlate (G-0.5) against the vertical gradient of the height map and take the SIGN.
Absolute orientation (image row order) is ambiguous, so the answer is read RELATIVE to the
sets whose convention IS known from the URL (the nor_dx ones): same sign = DirectX,
opposite sign = OpenGL.

Run with the DSH bundled python (Pillow + numpy):
  python Tools/art/_detect_normal_convention.py
"""
import json
import os

import numpy as np
from PIL import Image

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
STAGE = os.path.join(ROOT, "ArtStaging", "S48_Materials")
OUT = os.path.join(ROOT, "build", "e2a", "normal_convention.json")

# id -> known convention from the manifest source_url ("dx" / "gl" / None = measure)
KNOWN = {
    "ground_dirt_path_01": "dx",
    "ground_grass_worn_01": "dx",
    "ground_gravel_01": "dx",
    "ground_leaf_litter_01": "dx",
    "ground_mud_wet_01": "dx",
    "snow_trampled_01": "dx",
    "cliff_face_temperate": "dx",
    "cliff_strata_rock06": "dx",
    "cliff_strata_sedimentary": "dx",
    "bark_brown_02": "dx",
    "leaf_single_01": None,
    "water_foam_01": None,
    "water_puddle_wet_01": None,
    "water_shore_transition_01": None,
}


def load_gray(path, size=512):
    with Image.open(path) as img:
        img = img.convert("L").resize((size, size), Image.BILINEAR)
        return np.asarray(img, dtype=np.float32) / 255.0


def load_rgb(path, size=512):
    with Image.open(path) as img:
        return np.asarray(img.convert("RGB").resize((size, size), Image.BILINEAR),
                          dtype=np.float32) / 255.0


def correlate(normal_path, height_path):
    n = load_rgb(normal_path)
    h = load_gray(height_path)
    g = n[:, :, 1] - 0.5
    dv = np.gradient(h, axis=0)
    # cosine similarity is enough: scale-free, sign is what matters
    denom = np.linalg.norm(g) * np.linalg.norm(dv)
    if denom < 1e-9:
        return 0.0
    return float(np.sum(g * dv) / denom)


def main():
    manifest = json.load(open(os.path.join(STAGE, "manifest.json"), encoding="utf-8"))
    items = {it["id"]: it for it in manifest["items"]}
    rows = {}
    for key, known in KNOWN.items():
        item = items.get(key)
        if item is None:
            rows[key] = {"error": "item missing"}
            continue
        files = {f.get("map"): os.path.join(STAGE, f["path"].replace("/", os.sep))
                 for f in item["files"]}
        if "normal" not in files or "height" not in files:
            rows[key] = {"error": "normal/height missing", "maps": sorted(files)}
            continue
        if not os.path.isfile(files["normal"]) or not os.path.isfile(files["height"]):
            rows[key] = {"error": "file missing on disk"}
            continue
        corr = correlate(files["normal"], files["height"])
        rows[key] = {"corr": round(corr, 5), "known": known, "source_url": item.get("source_url")}
    # resolve sign convention
    dx = [r["corr"] for r in rows.values() if r.get("known") == "dx" and "corr" in r]
    for key, row in rows.items():
        if "corr" not in row:
            continue
        if dx:
            same = sum(1 for c in dx if (c > 0) == (row["corr"] > 0))
            row["matches_dx_sets"] = same
            row["of"] = len(dx)
            row["detected"] = "dx" if same * 2 >= len(dx) else "gl"
        else:
            row["detected"] = "unknown"
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8") as handle:
        json.dump(rows, handle, indent=1, ensure_ascii=False)

    print("%-28s %-10s %-10s %-9s %s" % ("id", "corr", "known", "detected", "verdict"))
    for key, row in sorted(rows.items()):
        if "corr" not in row:
            print("%-28s %s" % (key, row.get("error")))
            continue
        verdict = "ok"
        if row.get("known") and row["detected"] != row["known"]:
            verdict = "MISMATCH"
        print("%-28s %-10.4f %-10s %-9s %s" % (key, row["corr"], row.get("known"),
                                               row.get("detected"), verdict))
    print("wrote", OUT)


main()
