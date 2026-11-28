# -*- coding: utf-8 -*-
"""Repair experiments for the machines whose union is not watertight.

  blender.exe -b --factory-startup --python probe_repair.py -- --ids storage_tank,generator

For each machine: fuse once, then report boundary / non-manifold / component counts at a
few merge distances.  The point is to find, once, the post-process that closes every case
instead of hand-moving six different parts.
"""
import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import bpy  # noqa: E402
import bmesh  # noqa: E402

import s42_core as C  # noqa: E402
import machines as M  # noqa: E402


def counts(bm):
    bnd = sum(1 for e in bm.edges if len(e.link_faces) == 1)
    nm = sum(1 for e in bm.edges if len(e.link_faces) > 2)
    # connected components over the edge graph
    seen = set()
    comps = 0
    for v in bm.verts:
        if v.index in seen:
            continue
        comps += 1
        stack = [v]
        seen.add(v.index)
        while stack:
            cur = stack.pop()
            for e in cur.link_edges:
                o = e.other_vert(cur)
                if o.index not in seen:
                    seen.add(o.index)
                    stack.append(o)
    return bnd, nm, comps


def main():
    argv = sys.argv
    argv = argv[argv.index('--') + 1:] if '--' in argv else []
    ap = argparse.ArgumentParser()
    ap.add_argument('--ids', required=True)
    ap.add_argument('--merges', default='0.00025,0.001,0.003,0.008')
    a = ap.parse_args(argv)
    merges = [float(x) for x in a.merges.split(',')]

    for mid in a.ids.split(','):
        fn, _fp = M.BUILDERS[mid]
        parts = fn()
        C.reset_scene()
        C.build_materials(C.TEX_HI)
        ob = C.fuse(parts, 'p', lod=0)
        me = ob.data
        for mg in merges:
            bm = bmesh.new()
            bm.from_mesh(me)
            bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=mg)
            bmesh.ops.dissolve_degenerate(bm, dist=mg * 0.6, edges=bm.edges)
            bm.verts.index_update()
            bnd, nm, comps = counts(bm)
            bm.free()
            print('REPAIR %-18s merge=%-8s bnd=%-3d nm=%-3d comp=%d' % (mid, mg, bnd, nm, comps))
        bpy.data.objects.remove(ob, do_unlink=True)


if __name__ == '__main__':
    main()
