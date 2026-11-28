# -*- coding: utf-8 -*-
"""W5 · 截图量化：吉卜力风格化前后的可测量对比。

指标（与报告里的四条硬指标一一对应）：
  唯一色数        : 4 bit/通道分桶后的色数 + 精确 24 bit 色数
  饱和度均值      : HSV 的 S 均值
  色相方差        : 彩度 >0.15 的像素上，色相圆方差的平方根（度）
  天空硬色带      : 天空蒙版内，水平相隔 8 px 的亮度差 > 8/255 的像素占比
  黑位 / 白位     : 亮度 p1 / p99（要求 >=0.04 / <=0.96）
  高光-阴影色温差 : 非天空像素的 top5% / bottom5% 亮度组的平均色 CCT 差（K）

用法：
  python Tools/art/w5_analyze.py before.png after.png [--json out.json]
"""
import argparse
import json
import math

import numpy as np
from PIL import Image


def load(path):
    im = Image.open(path).convert("RGB")
    a = np.asarray(im).astype(np.float64) / 255.0
    return a


def luma(a):
    return 0.2126 * a[..., 0] + 0.7152 * a[..., 1] + 0.0722 * a[..., 2]


def srgb_to_linear(a):
    return np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)


def rgb_to_hsv(a):
    r, g, b = a[..., 0], a[..., 1], a[..., 2]
    mx = np.max(a, axis=-1)
    mn = np.min(a, axis=-1)
    d = mx - mn
    s = np.where(mx > 1e-6, d / np.maximum(mx, 1e-6), 0.0)
    h = np.zeros_like(mx)
    # 标准分段色相（度）
    m = (mx == r) & (d > 1e-9)
    h[m] = ((g[m] - b[m]) / d[m]) % 6.0
    m = (mx == g) & (d > 1e-9)
    h[m] = (b[m] - r[m]) / d[m] + 2.0
    m = (mx == b) & (d > 1e-9)
    h[m] = (r[m] - g[m]) / d[m] + 4.0
    return h * 60.0, s, mx


def _planckian_xy(t):
    """黑体轨迹（Krystek 1985 近似，1000-25000 K 内 uv 误差 < 1e-4）。"""
    t = max(1000.0, min(25000.0, t))
    u = (0.860117757 + 1.54118254e-4 * t + 1.28641212e-7 * t * t) / \
        (1.0 + 8.42420235e-4 * t + 7.08145163e-7 * t * t)
    v = (0.317398726 + 4.22806245e-5 * t + 4.20481691e-8 * t * t) / \
        (1.0 - 2.89741816e-5 * t + 1.61456053e-7 * t * t)
    den = 2.0 * u - 8.0 * v + 4.0
    return (3.0 * u / den, 2.0 * v / den)


def xy_to_cct(rgb):
    """平均色 → 相关色温：在普朗克轨迹上找最近点（比麦卡米近似稳，中性色也不炸）。"""
    lin = srgb_to_linear(np.clip(rgb, 0.0, 1.0))
    X = 0.4124 * lin[0] + 0.3576 * lin[1] + 0.1805 * lin[2]
    Y = 0.2126 * lin[0] + 0.7152 * lin[1] + 0.0722 * lin[2]
    Z = 0.0193 * lin[0] + 0.1192 * lin[1] + 0.9505 * lin[2]
    tot = X + Y + Z
    if tot <= 1e-9:
        return float("nan")
    x, y = X / tot, Y / tot
    best_t, best_d = float("nan"), 1e9
    for t in range(1000, 25001, 25):
        px, py = _planckian_xy(t)
        d = (px - x) ** 2 + (py - y) ** 2
        if d < best_d:
            best_d, best_t = d, float(t)
    return best_t


def sky_mask(a):
    """天空：偏蓝且不太暗（同机位下地平线以上）。"""
    l = luma(a)
    blue_over_red = a[..., 2] - a[..., 0]
    return (blue_over_red > 0.02) & (l > 0.45)


def band_metric(a):
    """天空蒙版内水平 8 px 邻域的亮度突变占比。"""
    mask = sky_mask(a)
    l = luma(a)
    if mask.sum() < 1000:
        return None, int(mask.sum())
    dl = np.abs(l[:, 8:] - l[:, :-8])
    m2 = mask[:, 8:] & mask[:, :-8]
    if m2.sum() == 0:
        return None, 0
    bad = (dl > 8.0 / 255.0) & m2
    return float(bad.sum()) / float(m2.sum()), int(m2.sum())


def analyze(path):
    a = load(path)
    h, s, v = rgb_to_hsv(a)
    l = luma(a)
    # 唯一色数
    q = (np.floor(a * 15.999) / 15.0 * 255.0).astype(np.uint8)
    uniq4 = len({(int(p[0]), int(p[1]), int(p[2])) for p in q.reshape(-1, 3)[::7]})
    uniq_exact = len({(int(p[0]), int(p[1]), int(p[2]))
                      for p in (a * 255.0).astype(np.uint8).reshape(-1, 3)[::5]})
    # 色相圆方差（彩度足够高的像素）
    sel = s > 0.15
    if sel.sum() > 100:
        ang = np.deg2rad(h[sel])
        R = math.hypot(np.cos(ang).mean(), np.sin(ang).mean())
        R = min(1.0, max(1e-6, R))
        hue_std = math.degrees(math.sqrt(-2.0 * math.log(R)))
    else:
        hue_std = float("nan")
    # 黑位/白位
    p1, p99 = float(np.percentile(l, 1)), float(np.percentile(l, 99))
    # 高光/阴影色温（非天空）
    non_sky = ~sky_mask(a)
    lt = l[non_sky]
    if lt.size > 1000:
        hi_thr = np.percentile(lt, 95)
        lo_thr = np.percentile(lt, 5)
        hi = a[non_sky & (l >= hi_thr)].mean(axis=0)
        lo = a[non_sky & (l <= lo_thr)].mean(axis=0)
    else:
        hi = lo = np.array([0.5, 0.5, 0.5])
    cct_hi, cct_lo = xy_to_cct(hi), xy_to_cct(lo)
    band, band_px = band_metric(a)
    return {
        "file": path,
        "unique_4bit_sampled": uniq4,
        "unique_exact_sampled": uniq_exact,
        "saturation_mean": float(s.mean()),
        "hue_circular_std_deg": hue_std,
        "luma_p1": p1,
        "luma_p99": p99,
        "sky_band_pct": None if band is None else band * 100.0,
        "sky_band_pixels": band_px,
        "highlight_rgb": [round(float(x), 4) for x in hi],
        "shadow_rgb": [round(float(x), 4) for x in lo],
        "highlight_cct_k": round(cct_hi, 1) if math.isfinite(cct_hi) else None,
        "shadow_cct_k": round(cct_lo, 1) if math.isfinite(cct_lo) else None,
        "highlight_minus_shadow_k": (round(cct_hi - cct_lo, 1)
                                     if math.isfinite(cct_hi) and math.isfinite(cct_lo) else None),
        "size": list(a.shape[:2]),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("images", nargs="+")
    ap.add_argument("--json", default=None)
    args = ap.parse_args()
    out = [analyze(p) for p in args.images]
    print(json.dumps(out, ensure_ascii=False, indent=1))
    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump(out, f, ensure_ascii=False, indent=1)


if __name__ == "__main__":
    main()
