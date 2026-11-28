# -*- coding: utf-8 -*-
"""List the detached shells of a machine after its union.

  blender.exe -b --factory-startup --python probe_islands.py -- --id storage_tank

Each island is reported with its vertex count, bounding box and the authored parts whose
boxes contain it, so a stray shell can be traced back to the geometry that failed to bite.
"""
import argparse
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import bpy  # noqa: E402
import bmesh  # noqa: E402

import s42_core as C  # noqa: E402
import machines as M  # noqa: E402


def main():
    argv = sys.argv
    argv = argv[argv.index('--') + 1:] if '--' in argv else []
    ap = argparse.ArgumentParser()
    ap.add_argument('--id', required=True)
    a = ap.parse_args(argv)

    fn, _fp = M.BUILDERS[a.id]
    parts = fn()
    boxes = []
    for i, p in enumerate(parts):
        xs = [v.co.x for v in p.bm.verts]
        ys = [v.co.y for v in p.bm.verts]
        zs = [v.co.z for v in p.bm.verts]
        boxes.append((i, [min(xs), max(xs), min(ys), max(ys), min(zs), max(zs)]))

    C.reset_scene()
    C.build_materials(C.TEX_HI)
    ob = C.fuse(parts, 'p', lod=0)
    C.cleanup(ob)

    bm = bmesh.new()
    bm.from_mesh(ob.data)
    bm.verts.index_update()
    seen = set()
    islands = []
    for v in bm.verts:
        if v.index in seen:
            continue
        stack, group = [v], []
        seen.add(v.index)
        while stack:
            cur = stack.pop()
            group.append(cur)
            for e in cur.link_edges:
                o = e.other_vert(cur)
                if o.index not in seen:
                    seen.add(o.index)
                    stack.append(o)
        xs = [x.co.x for x in group]
        ys = [x.co.y for x in group]
        zs = [x.co.z for x in group]
        islands.append((len(group), [min(xs), max(xs), min(ys), max(ys), min(zs), max(zs)]))
    islands.sort(key=lambda t: -t[0])
    print('ISLANDS %d' % len(islands))
    for n, b in islands:
        # Rank parts by box distance, not containment: a detail floating off a curved
        # shell is *near* its host but contained in nothing, and containment lookup says
        # "no owner" exactly when the answer matters.
        ranked = []
        for i, bb in boxes:
            dx = max(bb[0] - b[1], b[0] - bb[1], 0.0)
            dy = max(bb[2] - b[3], b[2] - bb[3], 0.0)
            dz = max(bb[4] - b[5], b[4] - bb[5], 0.0)
            ranked.append((math.sqrt(dx * dx + dy * dy + dz * dz), i))
        ranked.sort()
        near = ['%d@%.3f' % (i, d) for d, i in ranked[:6]]
        print('  verts=%-4d x[%+.3f,%+.3f] y[%+.3f,%+.3f] z[%+.3f,%+.3f]  near=%s'
              % (n, b[0], b[1], b[2], b[3], b[4], b[5], ', '.join(near)))
    bm.free()
    bpy.data.objects.remove(ob, do_unlink=True)


if __name__ == '__main__':
    main()
