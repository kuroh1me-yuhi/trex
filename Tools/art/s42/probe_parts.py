# -*- coding: utf-8 -*-
"""List a machine's authored parts in build order (index, material, uv mode, bbox).

  blender.exe -b --factory-startup --python probe_parts.py -- --id generator
"""
import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import machines as M  # noqa: E402


def main():
    argv = sys.argv
    argv = argv[argv.index('--') + 1:] if '--' in argv else []
    ap = argparse.ArgumentParser()
    ap.add_argument('--id', required=True)
    a = ap.parse_args(argv)
    fn, _ = M.BUILDERS[a.id]
    for i, p in enumerate(fn()):
        xs = [v.co.x for v in p.bm.verts]
        ys = [v.co.y for v in p.bm.verts]
        zs = [v.co.z for v in p.bm.verts]
        print('%3d  mat=%d %-6s  x[%+.3f,%+.3f] y[%+.3f,%+.3f] z[%+.3f,%+.3f]'
              % (i, p.mat, p.mode, min(xs), max(xs), min(ys), max(ys), min(zs), max(zs)))


if __name__ == '__main__':
    main()
