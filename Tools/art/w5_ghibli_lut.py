"""world - W5: bake the "Ghibli" colour-grading LUT (replaces the old Flat posterize LUT).

The W0 Flat LUT is a posterize+desaturate look (sat 0.82 / contrast 1.14 / 6 steps): that is
what turned the sky into pink and green bands. W5 re-grades for a Ghibli look instead:

  1. exposure   : +0.20 EV (lifted in linear light, written back as sRGB)
  2. contrast   : 0.97 around 0.5 (softer than the source, no hard S-curve)
  3. saturation : 1.10 (a touch above realistic - Ghibli is saturated, not grey)
  4. split tone : shadows toward #5A6E9C (blue violet), highlights toward #F4E3C1 (cream)
  5. foliage    : greens pulled toward #6FA84E (yellow-green, not blue-green)
  6. sky        : cyans/blues pulled toward #7FB2CF (hue ~202 deg)
  7. clamp      : black floor 0.075 (never pure black), white ceiling 0.985 (never blown)

The shader (PostProcessCombineLUTs.usf) samples this LUT as sRGB-encoded data, so the values
written here are the sRGB-encoded output of the transform above - exactly the convention
Tools/art/e3_lut_strip.py documents and the existing T_LUT_E3_Flat follows.

Run (host python):
  python Tools/art/w5_ghibli_lut.py build/w5/LUT_Ghibli_33.cube
  python Tools/art/e3_lut_strip.py build/w5/LUT_Ghibli_33.cube \
      ArtStaging/W5_LUT/T_LUT_E3_Flat_16.png
"""
import argparse
import colorsys


def srgb_to_linear(c):
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def linear_to_srgb(c):
    c = max(0.0, min(1.0, c))
    return c * 12.92 if c <= 0.0031308 else 1.055 * (c ** (1.0 / 2.4)) - 0.055


def smoothstep(edge0, edge1, x):
    if edge1 <= edge0:
        return 1.0 if x >= edge1 else 0.0
    t = max(0.0, min(1.0, (x - edge0) / (edge1 - edge0)))
    return t * t * (3.0 - 2.0 * t)


SHADOW_TARGET = (0x5A / 255.0, 0x6E / 255.0, 0x9C / 255.0)
HIGHLIGHT_TARGET = (0xF4 / 255.0, 0xE3 / 255.0, 0xC1 / 255.0)
FOLIAGE_TARGET = (0x6F / 255.0, 0xA8 / 255.0, 0x4E / 255.0)
SKY_TARGET = (0x7F / 255.0, 0xB2 / 255.0, 0xCF / 255.0)


def apply_ghibli(rgb):
    r, g, b = rgb

    # 1) exposure +0.20 EV in linear light
    kr = linear_to_srgb(srgb_to_linear(r) * 1.1487)
    kg = linear_to_srgb(srgb_to_linear(g) * 1.1487)
    kb = linear_to_srgb(srgb_to_linear(b) * 1.1487)

    # 2) soft contrast around 0.5
    kr = 0.5 + (kr - 0.5) * 0.97
    kg = 0.5 + (kg - 0.5) * 0.97
    kb = 0.5 + (kb - 0.5) * 0.97

    # 3) saturation 1.10 toward Rec.709 luma
    luma = 0.2126 * kr + 0.7152 * kg + 0.0722 * kb
    kr = luma + (kr - luma) * 1.10
    kg = luma + (kg - luma) * 1.10
    kb = luma + (kb - luma) * 1.10

    # 4) split tone: blue-violet shadows, cream highlights
    w_s = 1.0 - smoothstep(0.02, 0.42, luma)
    w_h = smoothstep(0.58, 1.0, luma)
    s_amt = 0.26 * w_s
    h_amt = 0.20 * w_h
    kr = kr * (1.0 - s_amt) + SHADOW_TARGET[0] * s_amt
    kg = kg * (1.0 - s_amt) + SHADOW_TARGET[1] * s_amt
    kb = kb * (1.0 - s_amt) + SHADOW_TARGET[2] * s_amt
    kr = kr * (1.0 - h_amt) + HIGHLIGHT_TARGET[0] * h_amt
    kg = kg * (1.0 - h_amt) + HIGHLIGHT_TARGET[1] * h_amt
    kb = kb * (1.0 - h_amt) + HIGHLIGHT_TARGET[2] * h_amt

    # 5/6) hue steering: foliage -> yellow-green, sky -> cyan blue
    kr = max(0.0, min(1.0, kr))
    kg = max(0.0, min(1.0, kg))
    kb = max(0.0, min(1.0, kb))
    h, s, v = colorsys.rgb_to_hsv(kr, kg, kb)
    hue_deg = h * 360.0
    if 70.0 <= hue_deg <= 165.0:
        # 草地上偏黄（>110 太青，<90 太黄）
        target = 100.0
        want = FOLIAGE_TARGET
        amt = 0.22
    elif 175.0 <= hue_deg <= 250.0:
        target = 202.0
        want = SKY_TARGET
        amt = 0.24
    else:
        target = None
    if target is not None:
        th = target / 360.0
        tr, tg, tb = colorsys.hsv_to_rgb(th, s, v)
        # 只推色相与彩度，亮度保持（否则阴影里的草会被推成灰）
        kr = kr * (1.0 - amt) + tr * amt
        kg = kg * (1.0 - amt) + tg * amt
        kb = kb * (1.0 - amt) + tb * amt

    # 7) clamp: no pure black, no blowout
    out = []
    for v in (kr, kg, kb):
        v = max(0.075, min(0.985, v))
        out.append(v)
    return tuple(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out", help="output .cube path")
    ap.add_argument("--size", type=int, default=33, help="LUT edge size (33 resamples to 16^3 exactly)")
    args = ap.parse_args()

    n = args.size
    lines = [
        'TITLE "world W5 Ghibli grading LUT"',
        "LUT_3D_SIZE %d" % n,
        "DOMAIN_MIN 0.0 0.0 0.0",
        "DOMAIN_MAX 1.0 1.0 1.0",
        "",
    ]
    for bi in range(n):
        for gi in range(n):
            for ri in range(n):
                rgb = (ri / (n - 1.0), gi / (n - 1.0), bi / (n - 1.0))
                out = apply_ghibli(rgb)
                lines.append("%.6f %.6f %.6f" % out)

    with open(args.out, "w", encoding="utf-8", newline="\n") as handle:
        handle.write("\n".join(lines) + "\n")
    print("wrote %s (%d^3)" % (args.out, n))

    # 自检：暗部/高光的目标色温方向 + 黑位
    print("black  -> %s" % (apply_ghibli((0.0, 0.0, 0.0)),))
    print("white  -> %s" % (apply_ghibli((1.0, 1.0, 1.0)),))
    print("grass  -> %s" % (apply_ghibli((0.29, 0.47, 0.18)),))
    print("sky    -> %s" % (apply_ghibli((0.35, 0.56, 0.78)),))


if __name__ == "__main__":
    main()
