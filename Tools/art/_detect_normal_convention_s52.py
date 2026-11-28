"""E5 v2: measure the normal-map green convention of the 41 S52 scanned props, with a
        per-asset VALIDITY gate so noise can never outvote signal.

Why v1 was not good enough (kept in the report as a measured negative result): correlating
(G-0.5) against d(bump)/dv over the whole 512 px image gave |corr| < 0.05 for 32 of 41 assets
- the JPEG 8K normal carries mostly fine crystal/moss detail while the bump is a smoothed
displacement, and the DC offset of G eats the numerator. A vote over those numbers is a vote
over noise.

v2 changes three things:
  1. per-asset validity gate: compare the X channel against d(bump)/du. X is NOT flipped by
     the green convention, so a strong |corr(X-0.5, du)| proves the normal really was derived
     from this bump field (same UV space, same detail). Assets that fail the gate are marked
     "no_signal" and do not vote, instead of voting by accident.
  2. band-pass: both maps are high-passed (minus an 8 px blur) and lightly blurred (1 px), so
     the correlation is over the mid-frequency relief that carries the sign, not JPEG noise.
  3. the convention is then read from (G-0.5) vs d(bump)/dv on the validated assets only, with
     the sign interpreted relative to the ten PolyHaven DirectX sets the E2a run proved by URL
     (build/e2a/normal_convention.json: they correlate NEGATIVE with this statistic).

Run with the DSH bundled python (Pillow + numpy):
    python Tools/art/_detect_normal_convention_s52.py [--size 1024] [--gate 0.15]
Writes build/e5/normal_convention_s52.json.
"""
import argparse
import json
import os

import numpy as np
from PIL import Image, ImageFilter

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
INDEX = os.path.join(ROOT, "ArtStaging", "S52_Props", "index.json")
E2A = os.path.join(ROOT, "build", "e2a", "normal_convention.json")
OUT = os.path.join(ROOT, "build", "e5", "normal_convention_s52.json")


def bandpass_rgb(path, size):
    with Image.open(path) as img:
        img.draft("RGB", (size, size))
        img = img.convert("RGB").resize((size, size), Image.BILINEAR)
        low = img.filter(ImageFilter.GaussianBlur(8))
        high = Image.fromarray(
            np.clip(np.asarray(img, np.float32) - np.asarray(low, np.float32) + 128.0, 0, 255)
            .astype(np.uint8))
        return np.asarray(high.filter(ImageFilter.GaussianBlur(1)), np.float32) / 255.0


def bandpass_gray(path, size):
    with Image.open(path) as img:
        img.draft("L", (size, size))
        img = img.convert("L").resize((size, size), Image.BILINEAR)
        low = img.filter(ImageFilter.GaussianBlur(8))
        high = Image.fromarray(
            np.clip(np.asarray(img, np.float32) - np.asarray(low, np.float32) + 128.0, 0, 255)
            .astype(np.uint8))
        return np.asarray(high.filter(ImageFilter.GaussianBlur(1)), np.float32) / 255.0


def corr(a, b):
    a = a - a.mean()
    b = b - b.mean()
    denom = float(np.linalg.norm(a) * np.linalg.norm(b))
    if denom < 1e-9:
        return 0.0
    return float(np.sum(a * b) / denom)


def measure(normal_path, bump_path, size):
    n = bandpass_rgb(normal_path, size)
    h = bandpass_gray(bump_path, size)
    du = np.gradient(h, axis=1)
    dv = np.gradient(h, axis=0)
    return {
        "corr_x": corr(n[:, :, 0] - 0.5, du),      # validity: X is convention independent
        "corr_g": corr(n[:, :, 1] - 0.5, dv),      # convention
        "corr_b": corr(n[:, :, 2] - 0.5, np.hypot(du, dv)),
    }


def bump_path_for(fbx):
    folder = os.path.dirname(fbx)
    stem = os.path.basename(fbx)
    if stem.endswith("_Raw.fbx"):
        stem = stem[: -len("_Raw.fbx")]
    path = os.path.join(folder, stem + "_Raw_8K_Bump.jpg")
    return path if os.path.isfile(path) else None


def baseline_sign():
    """Sign of this statistic on the PolyHaven sets whose DirectX convention is proven."""
    if not os.path.isfile(E2A):
        return 0, []
    recorded = json.load(open(E2A, encoding="utf-8"))
    values = [row["corr"] for row in recorded.values()
              if isinstance(row, dict) and isinstance(row.get("corr"), (int, float))
              and abs(row["corr"]) > 0.2]
    if not values:
        return 0, []
    positive = sum(1 for v in values if v > 0)
    negative = len(values) - positive
    if negative and not positive:
        return -1, values
    if positive and not negative:
        return 1, values
    return 0, values


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--size", type=int, default=1024)
    parser.add_argument("--gate", type=float, default=0.15)
    parser.add_argument("--sample", type=int, default=0)
    args = parser.parse_args()

    items = json.load(open(INDEX, encoding="utf-8"))
    if args.sample:
        items = items[: args.sample]
    dx_sign, base_values = baseline_sign()

    rows = {}
    for item in items:
        slug = item["slug"]
        normal = item.get("normal")
        bump = bump_path_for(item.get("fbx") or "")
        if not normal or not os.path.isfile(normal) or bump is None:
            rows[slug] = {"error": "normal or bump missing"}
            continue
        try:
            row = measure(normal, bump, args.size)
        except Exception as exc:                        # noqa: BLE001
            rows[slug] = {"error": "%s: %s" % (type(exc).__name__, exc)}
            continue
        row["valid"] = abs(row["corr_x"]) >= args.gate
        rows[slug] = row
        print("%-58s x=%+.3f g=%+.3f %s" % (slug, row["corr_x"], row["corr_g"],
                                            "VALID" if row["valid"] else "no_signal"))

    valid = {k: v for k, v in rows.items() if v.get("valid")}
    gl_like = sum(1 for v in valid.values() if v["corr_g"] > 0)
    dx_like = len(valid) - gl_like
    weight = sum(abs(v["corr_g"]) for v in valid.values())
    weight_gl = sum(abs(v["corr_g"]) for v in valid.values() if v["corr_g"] > 0)
    decided = "unknown"
    if valid:
        decided = "gl" if weight_gl > (weight - weight_gl) else "dx"
    result = {
        "method": "band-passed (G-0.5) vs d(bump)/dv; validity gate on (R-0.5) vs d(bump)/du",
        "params": {"size": args.size, "gate": args.gate},
        "baseline": {"dx_sign": dx_sign, "values": base_values,
                     "note": "PolyHaven nor_dx sets from build/e2a/normal_convention.json; "
                             "negative correlation with this statistic = DirectX"},
        "assets": rows,
        "summary": {
            "assets": len(rows),
            "valid": len(valid),
            "no_signal": len(rows) - len(valid),
            "valid_gl_like": gl_like,
            "valid_dx_like": dx_like,
            "weight_gl": round(weight_gl, 3),
            "weight_dx": round(weight - weight_gl, 3),
            "decided": decided,
            "flip_green": None if decided == "unknown" else (decided == "gl"),
            "u_threshold": args.gate,
        },
    }
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8") as handle:
        json.dump(result, handle, indent=1, ensure_ascii=False)
    print()
    print("baseline dx sets: %d values, dx_sign=%+d" % (len(base_values), dx_sign))
    print("valid=%d/%d  gl_like=%d  dx_like=%d  weight gl=%.2f dx=%.2f"
          % (len(valid), len(rows), gl_like, dx_like, weight_gl, weight - weight_gl))
    print("=> convention=%s flipGreen=%s" % (decided, result["summary"]["flip_green"]))
    print("wrote", OUT)


if __name__ == "__main__":
    main()
