# -*- coding: utf-8 -*-
"""Component diagnostics for the kitgen machines.

  blender -b --factory-startup --python _diag6.py -- miner

Prints every connected component with its vertex count and bbox, so a floating
detail (the usual cause of components > 1) can be located without guessing.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bpy  # noqa: E402
import kit as K  # noqa: E402
import kitgen  # noqa: E402
import specs  # noqa: E402
import build_proto as BP  # noqa: E402


def comps(me):
    n = len(me.vertices)
    par = list(range(n))

    def find(a):
        while par[a] != a:
            par[a] = par[par[a]]
            a = par[a]
        return a

    def uni(a, b):
        ra, rb = find(a), find(b)
        if ra != rb:
            par[rb] = ra

    for e in me.edges:
        uni(e.vertices[0], e.vertices[1])
    groups = {}
    for i in range(n):
        groups.setdefault(find(i), []).append(i)
    out = []
    for root, vs in groups.items():
        xs = [me.vertices[i].co for i in vs]
        b0 = (min(v.x for v in xs), min(v.y for v in xs), min(v.z for v in vs) if False else min(v.z for v in xs))
        b1 = (max(v.x for v in xs), max(v.y for v in xs), max(v.z for v in xs))
        out.append((len(vs), b0, b1))
    out.sort(reverse=True)
    return out


def main():
    argv = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else ['miner']
    ids = [s for a in argv for s in a.split(',') if s]
    for did in ids:
        if did in BP.MACHINES:
            cfg = BP.MACHINES[did]
            fp, parts = cfg['fp'], cfg['parts']
        else:
            fn, fp, _t = specs.SPECS[did]
            sp = fn()
            sp['fp'] = fp
            parts = (lambda s: (lambda lod: kitgen.gen(s, lod)))(sp)

        bpy.ops.wm.read_factory_settings(use_empty=True)
        sc = bpy.context.scene
        coll = bpy.data.collections.new('D')
        sc.collection.children.link(coll)
        mats = [K.make_mat('S_%s' % k, s, 0) for s, k in ((K.W, 'W'), (K.D, 'D'), (K.M, 'M'))]
        pl = parts(0)
        ob = K.union_parts(pl, did + '_diag', coll, mats)
        K.clean_mesh(ob, 3)
        cs = comps(ob.data)
        print('DIAG %-18s parts=%-3d comps=%d' % (did, len(pl), len(cs)))
        if len(cs) > 1:
            for i, (nv, b0, b1) in enumerate(cs):
                print('  c%-2d verts=%-5d bbox=(%.3f,%.3f,%.3f)-(%.3f,%.3f,%.3f)'
                      % (i, nv, b0[0], b0[1], b0[2], b1[0], b1[1], b1[2]))


main()
