# -*- coding: utf-8 -*-
"""
Pre-merge Metalness + Roughness into one glTF-compatible ORM-ish JPEG:
  R = 255 (unused / occlusion slot), G = Roughness, B = Metalness
glTF metallicRoughnessTexture samples G for roughness and B for metallic, so a
single JPEG serves both inputs and the glTF exporter keeps it as JPEG instead of
re-encoding a lossless PNG (which was blowing the GLB budget).
"""
import os
import sys
import numpy as np
from PIL import Image

SRC = r'E:\ResourceLibrary\materials'
DST = r'E:\gameset\Tools\art\s42\_tex'
PKGS = [('acg_Metal032_2K', 'Metal032_2K-JPG'),
        ('acg_Metal021_2K', 'Metal021_2K-JPG'),
        ('acg_Metal064_2K', 'Metal064_2K-JPG')]


def build(dn, pf, size):
    od = os.path.join(DST, '%s_%d' % (dn, size))
    os.makedirs(od, exist_ok=True)
    r = Image.open(os.path.join(SRC, dn, pf + '_Roughness.jpg')).convert('L')
    m = Image.open(os.path.join(SRC, dn, pf + '_Metalness.jpg')).convert('L')
    if r.size != (size, size):
        r = r.resize((size, size), Image.LANCZOS)
    if m.size != (size, size):
        m = m.resize((size, size), Image.LANCZOS)
    ra = np.asarray(r, dtype=np.uint8)
    ma = np.asarray(m, dtype=np.uint8)
    out = np.empty((size, size, 3), dtype=np.uint8)
    out[..., 0] = 255
    out[..., 1] = ra
    out[..., 2] = ma
    p = os.path.join(od, pf + '_MR.jpg')
    Image.fromarray(out, 'RGB').save(p, 'JPEG', quality=82, subsampling=1, optimize=True)
    print('MR', p, round(os.path.getsize(p) / 1024, 1), 'KB')


for dn, pf in PKGS:
    for size in (1024, 512):
        build(dn, pf, size)
