"""world - W0: bake a "Flat / 平面化" colour-grading LUT as a .cube file.

What it does (in the order the GPU colour-grading path applies it):
  1. contrast   : pivot around 0.5, keeps mid-grey fixed
  2. saturation : lerp toward Rec.709 luma
  3. posterize  : quantise to N levels (this is the "平面" part - big flat colour bands)
  4. soften     : mix back toward the non-posterized value so it does not band to death
  5. gamma tilt : optional slight lift in the shadows (flat look usually lifts blacks)

Output size defaults to 33^3 so Tools/art/e3_lut_strip.py can take every even index and
land exactly on the 16^3 grid UE's PostProcessCombineLUTs.usf expects (see that script's
docstring for the shader constants). Pass --size 16 if you want the strip directly.

Run:
  python Tools/art/make_flat_lut.py build/e3/LUT_Flat_33.cube
  python Tools/art/e3_lut_strip.py build/e3/LUT_Flat_33.cube \
      ArtStaging/E3_LUT/T_LUT_E3_Flat_16.png

Then import the PNG into
  Content/Environment/Textures/Atmosphere/LUT/T_LUT_E3_Flat
(Texture2D, sRGB OFF, Mip Gen = NoMipmaps, Compression = Default/None).
"""
import argparse
import math


def smoothstep(x):
    x = max(0.0, min(1.0, x))
    return x * x * (3.0 - 2.0 * x)


def apply_transform(rgb, contrast, sat, steps, soften, lift):
    r, g, b = rgb
    luma = 0.2126 * r + 0.7152 * g + 0.0722 * b

    # 1. contrast around 0.5
    r = (r - 0.5) * contrast + 0.5
    g = (g - 0.5) * contrast + 0.5
    b = (b - 0.5) * contrast + 0.5

    # 2. saturation toward luma
    r = luma + (r - luma) * sat
    g = luma + (g - luma) * sat
    b = luma + (b - luma) * sat

    # 5. shadow lift (before posterize so the bands stay where we expect)
    for i, v in enumerate((r, g, b)):
        v = v + lift * (1.0 - smoothstep(v))
        v = max(0.0, min(1.0, v))
        if i == 0:
            r = v
        elif i == 1:
            g = v
        else:
            b = v

    # 3. posterize
    def quant(v):
        if steps <= 1:
            return v
        q = round(v * (steps - 1)) / (steps - 1)
        return q

    # 4. soften the banding
    qr, qg, qb = quant(r), quant(g), quant(b)
    r = qr * soften + r * (1.0 - soften)
    g = qg * soften + g * (1.0 - soften)
    b = qb * soften + b * (1.0 - soften)

    return tuple(max(0.0, min(1.0, v)) for v in (r, g, b))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out", help="output .cube path")
    ap.add_argument("--size", type=int, default=33, help="LUT edge size (33 -> resample to 16^3)")
    ap.add_argument("--contrast", type=float, default=1.14)
    ap.add_argument("--sat", type=float, default=0.82)
    ap.add_argument("--steps", type=int, default=6)
    ap.add_argument("--soften", type=float, default=0.7)
    ap.add_argument("--lift", type=float, default=0.02)
    args = ap.parse_args()

    n = args.size
    lines = [
        'TITLE "world Flat posterize LUT"',
        f"LUT_3D_SIZE {n}",
        "DOMAIN_MIN 0.0 0.0 0.0",
        "DOMAIN_MAX 1.0 1.0 1.0",
        "",
    ]
    # .cube order: red varies fastest, then green, then blue
    for bi in range(n):
        for gi in range(n):
            for ri in range(n):
                rgb = (ri / (n - 1), gi / (n - 1), bi / (n - 1))
                out = apply_transform(rgb, args.contrast, args.sat, args.steps, args.soften, args.lift)
                lines.append(f"{out[0]:.6f} {out[1]:.6f} {out[2]:.6f}")

    with open(args.out, "w", encoding="utf-8", newline="\n") as handle:
        handle.write("\n".join(lines) + "\n")

    print(f"wrote {args.out} ({n}^3, steps={args.steps} sat={args.sat} contrast={args.contrast})")


if __name__ == "__main__":
    main()
