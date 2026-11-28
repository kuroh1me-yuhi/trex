"""E2d: card-vs-ground brightness measurement for the vegetation-shading fix.

Two modes:

pair  (cards on / cards off, identical camera)
      world.e2d.run grass writes e2d_grass_2m.png and e2d_grass_2m_noveg.png from the same
      staged camera. Everything that differs between the two is vegetation (the cards and the
      0-20 m real-grass geometry) and its cast shadow. The mask therefore *is* the vegetation
      silhouette without any colour heuristics:
          mask   = |linear(on) - linear(off)| > threshold
          cards  = luminance statistics over mask
          ground = luminance statistics over a 19 px dilation ring around mask
          ratio  = cards / ground - 1      (E2d gate: |ratio| <= 0.30)
      It also reports the near-black fraction inside the mask, which is the "black dots" metric.

roi   (before / after, identical camera + identical ROI)
      Mean/median luminance, near-black fraction and green excess over a fixed rectangle, for
      the E2d before (build/e3) vs after (build/e2d) grass frames.

Usage:
  python Tools/art/_e2d_card_stats.py pair --on build/e2d/e2d_grass_2m.png \
      --off build/e2d/e2d_grass_2m_noveg.png --label grass_2m [--out ...] [--md ...]
  python Tools/art/_e2d_card_stats.py roi --before build/e2d/before/ground_grass_2m.png \
      --after build/e2d/grass_2m_fixed.png --box 300,560,1700,1000 --label grass_2m
"""
import argparse
import json
import os
import sys

import numpy as np
from PIL import Image, ImageFilter

DARK_LUMINANCE = 0.02   # linear; "reads as a black dot"
RING_PX = 19            # dilation kernel for the adjacent-ground ring


def load_linear(path):
    img = Image.open(path).convert("RGB")
    srgb = np.asarray(img).astype(np.float64) / 255.0
    lin = np.where(srgb <= 0.04045, srgb / 12.92, ((srgb + 0.055) / 1.055) ** 2.4)
    return srgb, lin


def luminance(lin):
    return lin[..., 0] * 0.2126 + lin[..., 1] * 0.7152 + lin[..., 2] * 0.0722


def summarize(values):
    values = np.asarray(values, dtype=np.float64)
    if values.size == 0:
        return {"pixels": 0}
    return {
        "pixels": int(values.size),
        "mean": float(values.mean()),
        "median": float(np.median(values)),
        "p05": float(np.percentile(values, 5)),
        "p95": float(np.percentile(values, 95)),
        "dark_fraction": float((values < DARK_LUMINANCE).mean()),
    }


def pair_stats(on_path, off_path, threshold, before_path=None):
    srgb_on, lin_on = load_linear(on_path)
    srgb_off, lin_off = load_linear(off_path)
    if srgb_on.shape != srgb_off.shape:
        raise SystemExit("image size mismatch: %s vs %s" % (on_path, off_path))
    diff = np.abs(lin_on - lin_off).max(axis=-1)
    mask = diff > threshold
    if mask.sum() == 0:
        raise SystemExit("empty vegetation mask (threshold %.4f)" % threshold)

    mask_u8 = Image.fromarray((mask * 255).astype(np.uint8), mode="L")
    ring = np.asarray(mask_u8.filter(ImageFilter.MaxFilter(RING_PX))) > 127
    ring &= ~mask

    lum_on = luminance(lin_on)
    cards = summarize(lum_on[mask])
    ground = summarize(lum_on[ring])
    ratio = (cards["mean"] / ground["mean"] - 1.0) if ground["mean"] > 1e-9 else float("nan")
    ratio_median = (cards["median"] / ground["median"] - 1.0) if ground["median"] > 1e-9 else \
        float("nan")

    cards_srgb = srgb_on[mask]
    out = {
        "label": os.path.splitext(os.path.basename(on_path))[0],
        "on": on_path,
        "off": off_path,
        "threshold": threshold,
        "vegetation_coverage": float(mask.mean()),
        "cards": cards,
        "ground": ground,
        "ratio_mean": float(ratio),
        "ratio_median": float(ratio_median),
        "card_mean_srgb_255": [float(cards_srgb[..., i].mean() * 255.0) for i in range(3)],
    }
    print("E2D_CARD %-22s cover=%.1f%% cards L50=%.3f ground L50=%.3f ratio(mean)=%+.1f%% "
          "ratio(med)=%+.1f%% dark=%.1f%%"
          % (out["label"], 100.0 * out["vegetation_coverage"], cards["median"],
             ground["median"], 100.0 * ratio, 100.0 * ratio_median,
             100.0 * cards["dark_fraction"]))

    if before_path:
        # The mask comes from the fixed pair; the before frame only has to be the same camera,
        # which is asserted by the "outside the mask" difference (same ground, same light).
        srgb_before, lin_before = load_linear(before_path)
        if srgb_before.shape != srgb_on.shape:
            raise SystemExit("before/fixed size mismatch")
        lum_before = luminance(lin_before)
        outside = float(np.abs(lin_before - lin_on)[~mask].mean())
        cards_b = summarize(lum_before[mask])
        ground_b = summarize(lum_before[ring])
        ratio_b = cards_b["mean"] / ground_b["mean"] - 1.0 if ground_b["mean"] > 1e-9 else \
            float("nan")
        ratio_b_med = cards_b["median"] / ground_b["median"] - 1.0 if ground_b["median"] > 1e-9 \
            else float("nan")
        out["before"] = {
            "path": before_path,
            "cards": cards_b,
            "ground": ground_b,
            "ratio_mean": float(ratio_b),
            "ratio_median": float(ratio_b_med),
            "outside_mask_diff": outside,
        }
        print("E2D_CARD before %-16s cards L50=%.3f ground L50=%.3f ratio(mean)=%+.1f%% "
              "ratio(med)=%+.1f%% dark=%.1f%% (outside-mask diff %.4f)"
              % (os.path.basename(before_path), cards_b["median"], ground_b["median"],
                 100.0 * ratio_b, 100.0 * ratio_b_med, 100.0 * cards_b["dark_fraction"],
                 outside))
    return out


def roi_stats(before_path, after_path, box):
    x0, y0, x1, y1 = box
    results = {}
    for label, path in (("before", before_path), ("after", after_path)):
        srgb, lin = load_linear(path)
        crop_srgb = srgb[y0:y1, x0:x1]
        crop_lin = lin[y0:y1, x0:x1]
        lum = luminance(crop_lin)
        green_excess = float((crop_srgb[..., 1] - crop_srgb[..., 0]).mean())
        results[label] = {
            "path": path,
            "mean_srgb_255": [float(crop_srgb[..., i].mean() * 255.0) for i in range(3)],
            "luminance": summarize(lum),
            "green_excess": green_excess,
        }
        print("E2D_ROI %-6s %-42s meanRGB=%s L50=%.3f dark=%.1f%% green_excess=%+.3f"
              % (label, os.path.basename(path),
                 "/".join("%.0f" % (crop_srgb[..., i].mean() * 255.0) for i in range(3)),
                 np.median(lum), 100.0 * float((lum < DARK_LUMINANCE).mean()), green_excess))
    before_l = results["before"]["luminance"]["median"]
    after_l = results["after"]["luminance"]["median"]
    results["delta_median_pct"] = float((after_l / before_l - 1.0) * 100.0) if before_l > 1e-9 \
        else float("nan")
    results["box"] = list(box)
    return results


def main(argv):
    parser = argparse.ArgumentParser()
    parser.add_argument("mode", choices=("pair", "roi"))
    parser.add_argument("--on", default=None)
    parser.add_argument("--off", default=None)
    parser.add_argument("--before", default=None)
    parser.add_argument("--after", default=None)
    parser.add_argument("--box", default="300,560,1700,1000")
    parser.add_argument("--threshold", type=float, default=0.01)
    parser.add_argument("--out", default=None)
    parser.add_argument("--md", default=None)
    args = parser.parse_args(argv)

    if args.mode == "pair":
        if not (args.on and args.off):
            raise SystemExit("pair needs --on and --off")
        result = pair_stats(args.on, args.off, args.threshold, args.before)
    else:
        if not (args.before and args.after):
            raise SystemExit("roi needs --before and --after")
        box = [int(v) for v in args.box.split(",")]
        result = roi_stats(args.before, args.after, box)

    if args.out:
        data = {}
        if os.path.exists(args.out):
            with open(args.out) as handle:
                data = json.load(handle)
        key = os.path.splitext(os.path.basename(args.on or args.after))[0]
        data[key] = result
        with open(args.out, "w") as handle:
            json.dump(data, handle, indent=1)
        print("wrote " + args.out)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
