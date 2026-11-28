"""world - E3: bake a .cube LUT into the 256x16 strip UE 5.8's legacy colour-grading path uses.

Why 16^3 and not the 32^3 strip the S48 pack ships:
  Engine/Shaders/Private/PostProcessCombineLUTs.usf samples an authored LUT with

      float3 UVW = GammaColor * (15.0/16.0) + (0.5/16.0);
      UnwrappedTexture3DSample(Texture, Sampler, UVW, 16, 1/16.0)

  and PostProcessCommon.ush documents the packing as "a volume texture 16x16x16 would be
  unwrapped to a 2d texture 256x16". The slice count and tile width are LITERALS in the
  shader, so a 1024x32 (32^3) strip drawn in that layout would be sampled as if it were 16^3.
  This script therefore resamples to 16^3 in exactly that layout:
      x = slice(blue) * 16 + red,   y = green
  and stores the .cube output values unchanged (the shader treats the sampled RGB as
  sRGB-encoded and converts with sRGBToLinear).

33 = 2*15 + 1, so the 16 grid points land exactly on even indices of the 33^3 cube - no
interpolation error is introduced by the resample.

Run (host python, Pillow + numpy):
  python Tools/art/e3_lut_strip.py ArtStaging/S48_Materials/generated/LUT_TealOrange_33.cube \
      build/e3/T_LUT_E3_TealOrange_16.png
"""
import json
import sys

import numpy as np
from PIL import Image


def read_cube(path):
    size = None
    values = []
    with open(path, "r", encoding="utf-8", errors="replace") as handle:
        for line in handle:
            line = line.strip()
            if not line or line.startswith("#") or line.startswith("TITLE") or line.startswith("DOMAIN"):
                continue
            if line.startswith("LUT_3D_SIZE"):
                size = int(line.split()[1])
                continue
            parts = line.split()
            if len(parts) == 3:
                values.append([float(v) for v in parts])
    if size is None:
        raise ValueError("LUT_3D_SIZE missing")
    array = np.asarray(values, dtype=np.float32)
    if array.shape[0] != size ** 3:
        raise ValueError(f"expected {size ** 3} entries, got {array.shape[0]}")
    # .cube order: red fastest, then green, then blue -> [b][g][r][rgb]
    return array.reshape(size, size, size, 3)


def bake(cube, out_size=16):
    size = cube.shape[0]
    # sample positions i/15 along each axis -> fractional cube indices, trilinear
    pos = np.linspace(0.0, float(size - 1), out_size, dtype=np.float32)
    i0 = np.clip(np.floor(pos).astype(np.int32), 0, size - 2)
    i1 = i0 + 1
    t = (pos - i0).astype(np.float32)
    # separable trilinear: r, then g, then b (cube axes are [b, g, r, 3])
    tmp1 = (cube[:, :, i0] * (1.0 - t)[None, None, :, None] +
            cube[:, :, i1] * t[None, None, :, None])                                  # [b,g,o,3]
    tmp2 = (tmp1[:, i0, :, :] * (1.0 - t)[None, :, None, None] +
            tmp1[:, i1, :, :] * t[None, :, None, None])                              # [b,o,o,3]
    grid = (tmp2[i0, :, :, :] * (1.0 - t)[:, None, None, None] +
            tmp2[i1, :, :, :] * t[:, None, None, None])                              # [o,o,o,3]

    width = out_size * out_size   # slices along X
    height = out_size
    image = np.zeros((height, width, 3), dtype=np.uint8)
    for b in range(out_size):
        for g in range(out_size):
            for r in range(out_size):
                x = b * out_size + r
                # shader V = green*(15/16) + 0.5/16 -> texel row g (UE keeps the image's
                # first row at V=0). The first E3 build had this flipped and turned every
                # green into magenta (build/e3/diag_nodome.png).
                y = g
                image[y, x] = np.clip(np.rint(grid[b, g, r] * 255.0), 0, 255)
    return Image.fromarray(image, mode="RGB")


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        raise SystemExit(2)
    cube_path, out_path = sys.argv[1], sys.argv[2]
    cube = read_cube(cube_path)
    image = bake(cube)
    image.save(out_path)
    # identity check: a "neutral" LUT must equal the sRGB identity ramp
    identity = np.zeros_like(np.asarray(image, dtype=np.int16))
    for b in range(16):
        for g in range(16):
            for r in range(16):
                x = b * 16 + r
                y = g
                identity[y, x] = (round(r * 255 / 15), round(g * 255 / 15), round(b * 255 / 15))
    deviation = np.abs(np.asarray(image, dtype=np.int16) - identity)
    report = {
        "cube": cube_path,
        "out": out_path,
        "size": [image.width, image.height],
        "layout": "x = blue*16 + red, y = green",
        "identity_max_error": int(deviation.max()),
        "identity_mean_error": float(deviation.mean()),
    }
    print("E3_LUT " + json.dumps(report))
    with open(out_path + ".json", "w", encoding="utf-8") as handle:
        json.dump(report, handle, indent=2)


main()
