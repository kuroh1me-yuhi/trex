import sys, os
sys.path.insert(0, r'E:\gameset\Tools\art\s42')
import bpy, bmesh, kit
from kit import W,D,M
import build_proto as B
bpy.ops.wm.read_factory_settings(use_empty=True)
coll = bpy.data.collections.new('T'); bpy.context.scene.collection.children.link(coll)
mats = [kit.make_mat('m%d'%s, s, 0) for s in (W,D,M)]
parts = B.furnace_parts(0)
ob = kit.union_parts(parts, 'T', coll, mats)
kit.clean_mesh(ob, 3)
bm = bmesh.new(); bm.from_mesh(ob.data)
bm.verts.ensure_lookup_table()
par = {v.index: v.index for v in bm.verts}
def f(a):
    while par[a]!=a:
        par[a]=par[par[a]]; a=par[a]
    return a
for e in bm.edges:
    ra,rb=f(e.verts[0].index), f(e.verts[1].index)
    if ra!=rb: par[ra]=rb
from collections import Counter
c=Counter()
groups={}
for v in bm.verts:
    r=f(v.index); c[r]+=1; groups.setdefault(r,[]).append(v.co.copy())
print('COMPONENTS', len(c))
for r,n in c.most_common():
    co=groups[r]
    xs=[p.x for p in co]; ys=[p.y for p in co]; zs=[p.z for p in co]
    print('  n=%d  bbox x[%.3f,%.3f] y[%.3f,%.3f] z[%.3f,%.3f]'%(n,min(xs),max(xs),min(ys),max(ys),min(zs),max(zs)))
print('HEADLESS_DIAG done')
