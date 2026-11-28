# S41c texture cache: downsample CC0 2K PBR packs to 1024/512 JPEG (q<=85).
# run with the DSH python (PIL available).
import os, sys, json
from PIL import Image

ROOT = r'E:\ResourceLibrary\materials'
OUT = r'E:\gameset\Tools\art\s42\_tex'

PACKS = {
    'body':  ('acg_Metal032_2K', 'Metal032_2K-JPG'),
    'frame': ('acg_Metal021_2K', 'Metal021_2K-JPG'),
    'bare':  ('acg_Metal064_2K', 'Metal064_2K-JPG'),
}
# suffix -> (PIL mode, quality)
MAPS = [
    ('_Color.jpg', 'RGB', 85),
    ('_Roughness.jpg', 'L', 80),
    ('_Metalness.jpg', 'L', 80),
    ('_NormalGL.jpg', 'RGB', 85),
]


def main():
    rep = {}
    for key, (dirname, prefix) in PACKS.items():
        src = os.path.join(ROOT, dirname)
        for res in (1024, 512):
            dst = os.path.join(OUT, f'{dirname}_{res}')
            os.makedirs(dst, exist_ok=True)
            for suf, mode, q in MAPS:
                p = os.path.join(src, prefix + suf)
                if not os.path.isfile(p):
                    print('MISSING', p)
                    continue
                im = Image.open(p)
                if mode == 'L':
                    im = im.convert('L')
                else:
                    im = im.convert('RGB')
                if max(im.size) > res:
                    im = im.resize((res, res), Image.LANCZOS)
                outp = os.path.join(dst, prefix + suf)
                if mode == 'RGB':
                    im.save(outp, 'JPEG', quality=q, optimize=True, subsampling=1)
                else:
                    im.save(outp, 'JPEG', quality=q, optimize=True)
                rep[os.path.relpath(outp, OUT)] = os.path.getsize(outp)
    print(json.dumps(rep, indent=1, sort_keys=True))
    tot = {}
    for k, v in rep.items():
        d = k.split(os.sep)[0]
        tot[d] = tot.get(d, 0) + v
    print('TOTALS')
    for k, v in sorted(tot.items()):
        print('  %-34s %8.1f KB' % (k, v / 1024.0))


main()
