# -*- coding: utf-8 -*-
"""Locate the geometry defects in one machine.

  blender.exe -b --factory-startup --python probe_union.py -- --id generator

Fuses the machine once, collects every boundary / non-manifold edge, and reports the
clusters plus which authored part's bounding box contains each cluster.  One union per
machine instead of eight, and it points at the part instead of at a vertex index.
"""
import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import bpy  # noqa: E402
import bmesh  # noqa: E402

import s42_core as C  # noqa: E402
import machines as M  # noqa: E402


def part_boxes(parts):
    out = []
    for i, p in enumerate(parts):
        xs = [v.co.x for v in p.bm.verts]
        ys = [v.co.y for v in p.bm.verts]
        zs = [v.co.z for v in p.bm.verts]
        out.append((i, [min(xs), max(xs), min(ys), max(ys), min(zs), max(zs)]))
    return out


def main():
    argv = sys.argv
    argv = argv[argv.index('--') + 1:] if '--' in argv else []
    ap = argparse.ArgumentParser()
    ap.add_argument('--id', required=True)
    a = ap.parse_args(argv)

    fn, _fp = M.BUILDERS[a.id]
    parts = fn()
    boxes = part_boxes(parts)
    C.reset_scene()
    C.build_materials(C.TEX_HI)
    ob = C.fuse(parts, 'probe', lod=0)
    C.cleanup(ob)

    bm = bmesh.new()
    bm.from_mesh(ob.data)
    bad = []
    for e in bm.edges:
        lf = len(e.link_faces)
        if lf != 2:
            m = (e.verts[0].co + e.verts[1].co) * 0.5
            bad.append((round(m.x, 3), round(m.y, 3), round(m.z, 3), lf))
    print('DEFECT_EDGES %d' % len(bad))

    # cluster by rounded position so one bad contact counts once
    seen = {}
    for x, y, z, lf in bad:
        key = (round(x, 1), round(y, 1), round(z, 1))
        seen.setdefault(key, []).append(lf)
    print('CLUSTERS %d' % len(seen))
    for (x, y, z), lfs in sorted(seen.items(), key=lambda kv: -len(kv[1]))[:10]:
        owners = []
        for i, b in boxes:
            if b[0] - 0.02 <= x <= b[1] + 0.02 and b[2] - 0.02 <= y <= b[3] + 0.02 \
                    and b[4] - 0.02 <= z <= b[5] + 0.02:
                owners.append(i)
        print('  cluster (%+.2f, %+.2f, %+.2f) n=%-3d faces=%s parts=%s'
              % (x, y, z, len(lfs), sorted(set(lfs)), owners[:12]))
    bm.free()
    bpy.data.objects.remove(ob, do_unlink=True)


if __name__ == '__main__':
    main()
