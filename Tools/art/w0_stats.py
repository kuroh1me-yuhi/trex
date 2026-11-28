# -*- coding: utf-8 -*-
"""W0 Flat · 图像统计：均值 / 亮度分位 / 饱和度 / 色阶数（posterize 量化档数）。

用法：
  python Tools/art/w0_stats.py <flat.png> <realistic.png> [out.json]
"""
import json
import sys

import numpy as np
from PIL import Image


def load(path):
    im = Image.open(path).convert("RGB")
    a = np.asarray(im).astype(np.float32) / 255.0
    return a


def stats(a, quant=32):
    lum_all = 0.2126 * a[:, :, 0] + 0.7152 * a[:, :, 1] + 0.0722 * a[:, :, 2]
    # 去掉纯 UI/纯黑边：全图直接用，另给「中间 90% 亮度」的裁剪版
    mx = a.max(axis=2)
    mn = a.min(axis=2)
    sat = np.where(mx > 1e-5, (mx - mn) / np.maximum(mx, 1e-5), 0.0)
    q = np.clip((lum_all * quant).astype(np.int32), 0, quant - 1)
    hist = np.bincount(q.ravel(), minlength=quant) / q.size
    occupied = int((hist > 0.005).sum())          # 占画面 >0.5% 的亮度档数（粗估色阶数）
    out = {
        "size": [int(a.shape[1]), int(a.shape[0])],
        "mean_rgb": [round(float(a[:, :, i].mean()), 4) for i in range(3)],
        "mean_lum": round(float(lum_all.mean()), 4),
        "lum_p1": round(float(np.percentile(lum_all, 1)), 4),
        "lum_p5": round(float(np.percentile(lum_all, 5)), 4),
        "lum_p50": round(float(np.percentile(lum_all, 50)), 4),
        "lum_p95": round(float(np.percentile(lum_all, 95)), 4),
        "lum_p99": round(float(np.percentile(lum_all, 99)), 4),
        "shadow_clip_frac": round(float((lum_all < 0.02).mean()), 4),
        "highlight_clip_frac": round(float((lum_all > 0.98).mean()), 4),
        "mean_sat": round(float(sat.mean()), 4),
        "sat_p50": round(float(np.percentile(sat, 50)), 4),
        "occupied_luma_bands_%d" % quant: occupied,
        "unique_luma_levels": int(np.unique(np.round(lum_all * 255).astype(np.int32)).size),
    }
    return out


def diff(a, b):
    if a.shape != b.shape:
        return {"error": "size mismatch %s vs %s" % (a.shape, b.shape)}
    d = np.abs(a - b)
    lum_a = 0.2126 * a[:, :, 0] + 0.7152 * a[:, :, 1] + 0.0722 * a[:, :, 2]
    lum_b = 0.2126 * b[:, :, 0] + 0.7152 * b[:, :, 1] + 0.0722 * b[:, :, 2]
    return {
        "mean_abs_diff": round(float(d.mean()), 5),
        "pct_pixels_changed_gt2": round(float((d.max(axis=2) > 0.02).mean() * 100.0), 2),
        "pct_pixels_changed_gt8": round(float((d.max(axis=2) > 0.08).mean() * 100.0), 2),
        "mean_lum_delta": round(float(lum_b.mean() - lum_a.mean()), 5),
    }


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    pa, pb = sys.argv[1], sys.argv[2]
    a, b = load(pa), load(pb)
    out = {"flat": pa, "realistic": pb,
           "flat_stats": stats(a), "realistic_stats": stats(b),
           "diff": diff(a, b)}
    print(json.dumps(out, indent=1, ensure_ascii=False))
    if len(sys.argv) > 3:
        with open(sys.argv[3], "w") as fh:
            json.dump(out, fh, indent=1, ensure_ascii=False)
    return 0


if __name__ == "__main__":
    sys.exit(main())
