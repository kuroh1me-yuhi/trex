"""world - 程序化噪波贴图生成器（可平铺）。

生成 4 张 UE 直接能用的贴图：
  T_Noise_FBM_512.png       值噪声 8 octaves 的 FBM（灰度，地表混合/云 mask）
  T_Noise_Worley_512.png    Worley / cellular 距离场（沙地、碎石、龟裂）
  T_Noise_Curl_256.png      旋度场（RG = 方向，水面流动/风场偏移）
  T_Noise_WaterN_512.png    由 FBM 高度场求梯度的法线图（水面/湿地面）

全部用**周期晶格**实现，所以四边严格可平铺（Tiling 关键）。

Run:
  python Tools/art/make_noise_textures.py ArtStaging/Noise
"""
import argparse
import os

import numpy as np
from PIL import Image


def _periodic_hash(ix, iy, seed, period):
    """整数晶格 -> [0,1) 伪随机；ix/iy 取模 period 保证平铺。"""
    x = np.mod(ix, period).astype(np.uint64)
    y = np.mod(iy, period).astype(np.uint64)
    h = (x * np.uint64(374761393) + y * np.uint64(668265263) + np.uint64(seed) * np.uint64(2246822519))
    h = h & np.uint64(0xFFFFFFFF)
    h = ((h ^ (h >> np.uint64(13))) * np.uint64(1274126177)) & np.uint64(0xFFFFFFFF)
    h = h ^ (h >> np.uint64(16))
    return (h & np.uint64(0xFFFFFF)).astype(np.float32) / float(0xFFFFFF)


def _smooth(t):
    return t * t * (3.0 - 2.0 * t)


def value_noise(size, period, seed):
    """周期值噪声：晶格上取 hash，平滑插值。"""
    coords = np.arange(size, dtype=np.float32)
    gx = coords * (period / size)
    gy = coords * (period / size)
    x0 = np.floor(gx).astype(np.int64)
    y0 = np.floor(gy).astype(np.int64)
    fx = _smooth(gx - x0)
    fy = _smooth(gy - y0)

    x0i, y0i = np.meshgrid(x0, y0, indexing="xy")
    fx2, fy2 = np.meshgrid(fx, fy, indexing="xy")

    v00 = _periodic_hash(x0i, y0i, seed, period)
    v10 = _periodic_hash(x0i + 1, y0i, seed, period)
    v01 = _periodic_hash(x0i, y0i + 1, seed, period)
    v11 = _periodic_hash(x0i + 1, y0i + 1, seed, period)

    a = v00 * (1 - fx2) + v10 * fx2
    b = v01 * (1 - fx2) + v11 * fx2
    return a * (1 - fy2) + b * fy2


def fbm(size, base_period, octaves, persistence, seed):
    total = np.zeros((size, size), dtype=np.float32)
    amp = 1.0
    norm = 0.0
    period = base_period
    for i in range(octaves):
        total += amp * value_noise(size, period, seed + i * 977)
        norm += amp
        amp *= persistence
        period *= 2
    return total / max(norm, 1e-6)


def worley(size, cells, seed):
    """周期 Worley：每格一个特征点，取最近距离。"""
    rng = np.random.default_rng(seed)
    pts = rng.random((cells, cells, 2)).astype(np.float32)
    coords = (np.arange(size, dtype=np.float32) + 0.5) / size * cells
    gx, gy = np.meshgrid(coords, coords, indexing="xy")

    best = np.full((size, size), 1e9, dtype=np.float32)
    base_x = np.floor(gx).astype(np.int64)
    base_y = np.floor(gy).astype(np.int64)
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            cell_x = base_x + dx
            cell_y = base_y + dy
            # 特征点按格号取模 -> 周期；格角本身不平铺，这样跨边界才算得对
            frac = pts[np.mod(cell_y, cells), np.mod(cell_x, cells)]
            px = cell_x + frac[..., 0]
            py = cell_y + frac[..., 1]
            d = np.sqrt((gx - px) ** 2 + (gy - py) ** 2)
            best = np.minimum(best, d)
    return np.clip(best, 0.0, 1.0)


def curl_from_height(height):
    """2D 旋度：RG = (dH/dy, -dH/dx) 归一化到 0..1。"""
    gy, gx = np.gradient(height)
    u = gy
    v = -gx
    mag = np.sqrt(u * u + v * v) + 1e-6
    u = u / mag * 0.5 + 0.5
    v = v / mag * 0.5 + 0.5
    return u, v


def normal_from_height(height, strength=2.0):
    gy, gx = np.gradient(height)
    nx = -gx * strength
    ny = -gy * strength
    nz = np.ones_like(height)
    ln = np.sqrt(nx * nx + ny * ny + nz * nz)
    return np.dstack([(nx / ln * 0.5 + 0.5), (ny / ln * 0.5 + 0.5), (nz / ln * 0.5 + 0.5)])


def to_u8(x):
    return (np.clip(x, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("outdir")
    ap.add_argument("--size", type=int, default=512)
    args = ap.parse_args()
    os.makedirs(args.outdir, exist_ok=True)

    size = args.size

    fbm_h = fbm(size, base_period=4, octaves=8, persistence=0.5, seed=17)
    Image.fromarray(to_u8(fbm_h), "L").save(os.path.join(args.outdir, f"T_Noise_FBM_{size}.png"))

    w = worley(size, cells=8, seed=91)
    Image.fromarray(to_u8(w), "L").save(os.path.join(args.outdir, f"T_Noise_Worley_{size}.png"))

    csize = max(128, size // 2)
    ch = fbm(csize, base_period=3, octaves=6, persistence=0.55, seed=5)
    u, v = curl_from_height(ch)
    Image.fromarray(np.dstack([to_u8(u), to_u8(v), np.full_like(u, 128, dtype=np.uint8)]), "RGB").save(
        os.path.join(args.outdir, f"T_Noise_Curl_{csize}.png"))

    wh = fbm(size, base_period=6, octaves=7, persistence=0.5, seed=23)
    nrm = normal_from_height(wh, strength=2.5)
    Image.fromarray(to_u8(nrm), "RGB").save(os.path.join(args.outdir, f"T_Noise_WaterN_{size}.png"))

    print(f"wrote 4 textures to {args.outdir}: FBM_{size}, Worley_{size}, Curl_{csize}, WaterN_{size}")


if __name__ == "__main__":
    main()
