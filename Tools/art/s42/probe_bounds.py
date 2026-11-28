# -*- coding: utf-8 -*-
"""Which part is blowing the footprint?

  blender.exe -b --factory-startup --python probe_bounds.py -- --id crusher_2

Builds the part list, measures each part's own bounding box (no union, no export), and
prints every part that reaches beyond `limit`.  Much faster than bisecting a build.
"""
import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import machines as M  # noqa: E402

INSET = 0.05


def main():
    argv = sys.argv
    argv = argv[argv.index('--') + 1:] if '--' in argv else []
    ap = argparse.ArgumentParser()
    ap.add_argument('--id', required=True)
    a = ap.parse_args(argv)

    fn, fp = M.BUILDERS[a.id]
    lim = [fp[0] / 2 - INSET, fp[1] / 2 - INSET]
    parts = fn()
    rows = []
    for i, p in enumerate(parts):
        xs = [v.co.x for v in p.bm.verts]
        ys = [v.co.y for v in p.bm.verts]
        zs = [v.co.z for v in p.bm.verts]
        bx = (max(abs(min(xs)), abs(max(xs))), max(abs(min(ys)), abs(max(ys))))
        rows.append((max(bx[0] - lim[0], bx[1] - lim[1]), i, bx, zs))
    rows.sort(reverse=True)
    print('LIMIT half x=%.3f y=%.3f  (%d parts)' % (lim[0], lim[1], len(parts)))
    for over, i, bx, zs in rows[:10]:
        print('  part %3d  over=%+.3f  half=(%.3f, %.3f)  z=(%.2f..%.2f)'
              % (i, over, bx[0], bx[1], min(zs), max(zs)))


if __name__ == '__main__':
    main()
