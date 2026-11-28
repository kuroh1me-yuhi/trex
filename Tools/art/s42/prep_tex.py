# -*- coding: utf-8 -*-
"""S41c texture set.  Three material slots, shared by all thirteen machines.

  slot 0  body    PaintedMetal012 (ambientCG CC0).  The colour map gets ONE uniform
                  linear gain with a smooth highlight shoulder so the mean lands on
                  #E9E7E2.  Hue / saturation / contrast are NOT touched - that
                  desaturation was the "plaster" failure of S41b.  Roughness, metalness
                  and normal are the raw CC0 maps.
                  The right-hand strip of the sheet (u 0.87-1.0) is repainted signal
                  yellow, so the structural bands and lamps reuse this slot; no vertex
                  colours, no extra material, and the band keeps the paint's tooth.
  slot 1  frame   Metal021 (ambientCG CC0) raw - dark structural grey.
  slot 2  accent  Metal032 (ambientCG CC0) raw - unpainted bare steel for
                  pipes, flanges, hinges, feet and worn lips.

Writes _tex/ (LOD0) and _tex_lo/ (LOD1).
Run:  python -X utf8 prep_tex.py
"""
import json
import os

from PIL import Image

ROOT = r'E:\gameset'
SRC = r'E:\ResourceLibrary\materials'
DST = os.path.join(ROOT, 'Tools', 'art', 's42', '_tex')
DST_LO = os.path.join(ROOT, 'Tools', 'art', 's42', '_tex_lo')
DST_CLEAN = os.path.join(ROOT, 'Tools', 'art', 's42', '_tex_clean')
DST_CLEAN_LO = os.path.join(ROOT, 'Tools', 'art', 's42', '_tex_clean_lo')

BODY = (os.path.join(SRC, 'pbr4k', 'painted_white_4K'), 'PaintedMetal012_4K-JPG', 'PaintedMetal012')
FRAME = (os.path.join(SRC, 'acg_Metal021_2K'), 'Metal021_2K-JPG', 'Metal021')
ACCENT = (os.path.join(SRC, 'acg_Metal032_2K'), 'Metal032_2K-JPG', 'Metal032')

TARGET = (0xE9, 0xE7, 0xE2)      # ceramic white body
YELLOW = (0xF0, 0xA8, 0x00)      # signal yellow, kept below the AgX desaturation knee
SIGNAL_U0 = 0.872                # paint lives in u <= 0.862
MAPS = (('_Color.jpg', 'color', 90), ('_Roughness.jpg', 'rough', 82),
        ('_Metalness.jpg', 'metal', 82), ('_NormalGL.jpg', 'normal', 88))

# flat values used inside the signal strip so the band reads as gloss-painted plate
SIGNAL_ROUGH = 100
SIGNAL_METAL = 0


def s2l(c):
    c = c / 255.0
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def l2s(v):
    v = max(0.0, min(1.0, v))
    return 255.0 * (v * 12.92 if v <= 0.0031308 else 1.055 * v ** (1 / 2.4) - 0.055)


def load(src, suffix, edge):
    d, pre, _ = src
    im = Image.open(os.path.join(d, pre + suffix)).convert('RGB')
    src_px = list(im.size)
    return im.resize((edge, edge), Image.LANCZOS), src_px


def save(im, folder, name, quality):
    p = os.path.join(folder, name)
    im.save(p, quality=quality, subsampling=2, optimize=True)
    return {'file': name, 'bytes': os.path.getsize(p)}


def shoulder_map(im, target, knee=0.70):
    """One uniform linear gain plus a smooth highlight shoulder, solved by bisection on
    the real pixel set so the mean lands on `target` without clipping the paint's own
    value structure.  No hue / saturation / contrast operator is used."""
    px = list(im.getdata())
    n = len(px)
    lin = [[s2l(p[i]) for p in px] for i in range(3)]
    tgt = sum(s2l(t) for t in target) / 3

    def shoulder(v):
        if v <= knee:
            return v
        return knee + (1.0 - knee) * (1.0 - 2.718281828 ** (-(v - knee) / (1.0 - knee)))

    def mean_at(g):
        return sum(sum(shoulder(x * g) for x in ch) / n for ch in lin) / 3

    lo, hi = 0.05, 16.0
    for _ in range(44):
        mid = (lo + hi) * 0.5
        if mean_at(mid) < tgt:
            lo = mid
        else:
            hi = mid
    g = (lo + hi) * 0.5

    lut = [[int(round(l2s(shoulder(s2l(v) * g)))) for v in range(256)] for _ in range(3)]
    out = im.copy()
    src, dst = im.load(), out.load()
    for y in range(im.size[1]):
        for x in range(im.size[0]):
            r, gg, b = src[x, y]
            dst[x, y] = (lut[0][r], lut[1][gg], lut[2][b])
    got = [l2s(sum(shoulder(x * g) for x in lin[i]) / n) for i in range(3)]
    return out, g, [round(v, 1) for v in got]


def de_rust(im, tooth=1.0, r=3.0, lim=9):
    """Turn the CC0 painted sheet into a CLEAN painted sheet for tier 2.

    PaintedMetal012 carries large corrosion blooms (100 px grey-tan patches with dark
    rims) sitting on a fine paint tooth of a few pixels.  A spot healer only eats the
    rims and leaves the patches, so this separates the two by amplitude instead: the
    sheet's own median colour is the clean paint, and every channel is clamped to
    median +/- lim.  The fine tooth (well inside that window) survives; the corrosion
    blooms (far outside it) are flattened away.  No hue, saturation or contrast
    operator is involved."""
    from PIL import ImageFilter
    fine = im.filter(ImageFilter.GaussianBlur(r))
    small = im.resize((64, 64), Image.BILINEAR)
    data = list(small.getdata())
    med = [sorted(c[i] for c in data)[len(data) // 2] for i in range(3)]
    fp = fine.load()
    out = im.copy()
    op = out.load()
    w, h = im.size
    for y in range(h):
        for x in range(w):
            t = fp[x, y]
            op[x, y] = (max(0, min(255, int(med[0] + max(-lim, min(lim, (t[0] - med[0]) * tooth))))),
                        max(0, min(255, int(med[1] + max(-lim, min(lim, (t[1] - med[1]) * tooth))))),
                        max(0, min(255, int(med[2] + max(-lim, min(lim, (t[2] - med[2]) * tooth))))))
    return out


def add_signal_strip(images, edge):
    """Repaint the right strip of every body map: yellow colour (modulated by the paint
    luminance so the band keeps its tooth), flat painted roughness, zero metalness,
    flat normal.  The paint UVs stay left of SIGNAL_U0."""
    x0 = int(round(edge * SIGNAL_U0))
    col, rough, metal, normal = images
    lum = col.convert('L')
    lpx = lum.load()
    cpx = col.load()
    rpx = rough.load()
    mpx = metal.load()
    npx = normal.load()
    for y in range(edge):
        for x in range(x0, edge):
            sx = min(edge - 1, int((x - x0) / max(1, edge - x0) * (x0 - 1)))
            v = lpx[sx, y] / 255.0
            k = 0.80 + 0.40 * v                       # 0.80 .. 1.20 tooth
            cpx[x, y] = tuple(min(255, max(0, int(round(ch * k)))) for ch in YELLOW)
            rpx[x, y] = (SIGNAL_ROUGH, SIGNAL_ROUGH, SIGNAL_ROUGH)
            mpx[x, y] = (SIGNAL_METAL, SIGNAL_METAL, SIGNAL_METAL)
            npx[x, y] = (128, 128, 255)
    return col, rough, metal, normal


def build(folder, body_edge, frame_edge, accent_edge, clean=False):
    os.makedirs(folder, exist_ok=True)
    meta = {'target_srgb': '#%02X%02X%02X' % TARGET,
            'signal_srgb': '#%02X%02X%02X' % YELLOW,
            'signal_uv_strip': [SIGNAL_U0, 1.0],
            'paint_uv_limit': 0.862,
            'clean_variant': bool(clean),
            'slots': {}}

    body_imgs = {}
    col, src_px = load(BODY, '_Color.jpg', body_edge)
    if clean:
        col = de_rust(col)
    col, gain, achieved = shoulder_map(col, TARGET)
    for suffix, key, _ in MAPS[1:]:
        body_imgs[key], spx = load(BODY, suffix, body_edge)
        body_imgs[key + '_src'] = spx
    rough = body_imgs['rough']
    metal = body_imgs['metal']
    normal = body_imgs['normal']
    col, rough, metal, normal = add_signal_strip([col, rough, metal, normal], body_edge)

    body = {'slot': 0, 'source_pack': BODY[2], 'licence': 'ambientCG CC0', 'edge': body_edge,
            'uniform_gain_linear': round(gain, 4), 'achieved_mean_srgb': achieved,
            'achieved_hex': '#%02X%02X%02X' % tuple(int(round(v)) for v in achieved),
            'note': 'single uniform linear gain + smooth highlight shoulder applied to the colour '
                    'map only; hue, saturation and contrast untouched; roughness, metalness and '
                    'normal are the raw CC0 maps; u>%.3f is repainted signal yellow'
                    % SIGNAL_U0 + ('; T2 clean variant: local dark-stain healing (de_rust) '
                                   'before the gain, bright paint tooth preserved' if clean else ''),
            'maps': {}}
    for key, im, q in (('color', col, 90), ('rough', rough, 82),
                       ('metal', metal, 82), ('normal', normal, 88)):
        body['maps'][key] = save(im, folder, 'body_%s.jpg' % key, q)
        body['maps'][key]['source_px'] = src_px
    meta['slots']['body'] = body

    for slot, src, prefix in ((1, FRAME, 'frame'), (2, ACCENT, 'accent')):
        rec = {'slot': slot, 'source_pack': src[2], 'licence': 'ambientCG CC0', 'edge': frame_edge,
               'note': 'raw CC0 colour, no correction', 'maps': {}}
        edge = frame_edge if slot == 1 else accent_edge
        for suffix, key, q in MAPS:
            im, spx = load(src, suffix, edge)
            rec['maps'][key] = save(im, folder, '%s_%s.jpg' % (prefix, key), q)
            rec['maps'][key]['source_px'] = spx
        meta['slots'][prefix] = rec

    meta['total_bytes'] = sum(m['bytes'] for s in meta['slots'].values() for m in s['maps'].values())
    with open(os.path.join(folder, 'meta.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump(meta, f, ensure_ascii=False, indent=2)
    return meta


def main():
    hi = build(DST, 1024, 512, 512)
    lo = build(DST_LO, 512, 256, 256)
    ch = build(DST_CLEAN, 1024, 512, 512, clean=True)
    cl = build(DST_CLEAN_LO, 512, 256, 256, clean=True)
    print('TEX LOD0 %.2f MB  LOD1 %.2f MB  body %s  gain %.4f'
          % (hi['total_bytes'] / 1e6, lo['total_bytes'] / 1e6,
             hi['slots']['body']['achieved_hex'], hi['slots']['body']['uniform_gain_linear']))
    print('TEX T2   %.2f MB  LOD1 %.2f MB  body %s  gain %.4f'
          % (ch['total_bytes'] / 1e6, cl['total_bytes'] / 1e6,
             ch['slots']['body']['achieved_hex'], ch['slots']['body']['uniform_gain_linear']))


if __name__ == '__main__':
    main()
